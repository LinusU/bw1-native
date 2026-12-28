// LHVideoPlayer drives the movie. BW1's Bink files contain video only, with
// music played separately by LHAudio. Decode synchronously, including seeks
// to the still frames used by the startup logos and loading screen tips.
#include <bink/bink.h>
#include <SDL3/SDL_log.h>

#ifdef BW1_FFMPEG
#include "frame_replay.h"
#include "platform.h"
#include <SDL3/SDL_timer.h>
#include <algorithm>
#include <memory>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

struct BINK
{
	AVFormatContext* file = nullptr;
	AVCodecContext* decoder = nullptr;
	AVPacket* packet = av_packet_alloc();
	AVFrame* image = av_frame_alloc();
	BINKSUMMARY info{};
	uint32_t target = 1, decoded = 0;
	// Bink keeps time in milliseconds, from a frame that was on time.
	uint32_t syncTime = 0, syncFrame = 0;

	~BINK()
	{
		av_frame_free(&image);
		av_packet_free(&packet);
		avcodec_free_context(&decoder);
		avformat_close_input(&file);
	}

	bool Open(const char* name)
	{
		auto* format = av_find_input_format("bink");
		auto* codec = avcodec_find_decoder(AV_CODEC_ID_BINKVIDEO);
		if (!format || !codec || !packet || !image ||
		    avformat_open_input(&file, bw1::TranslatePath(name).c_str(), format, nullptr) < 0 ||
		    file->nb_streams != 1)
			return false;
		auto* stream = file->streams[0];
		auto* params = stream->codecpar;
		// LHVideoPlayer allocates a 16-bit pixel array and tiles in 256-pixel squares.
		if (params->codec_id != AV_CODEC_ID_BINKVIDEO || params->width <= 0 || params->width > 4096 ||
		    params->height <= 0 || params->height > 4096 || stream->duration <= 0 || stream->duration > INT32_MAX ||
		    stream->time_base.num <= 0 || stream->time_base.den < stream->time_base.num)
			return false;
		decoder = avcodec_alloc_context3(codec);
		if (!decoder || avcodec_parameters_to_context(decoder, params) < 0 || avcodec_open2(decoder, codec, nullptr) < 0)
			return false;
		info.Width = params->width;
		info.Height = params->height;
		info.TotalFrames = stream->duration;
		info.FileFrameRate = info.FrameRate = stream->time_base.den;
		info.FileFrameRateDiv = info.FrameRateDiv = stream->time_base.num;
		return true;
	}

	static uint32_t Milliseconds()
	{
		auto* replay = bw1::FrameReplay::Get();
		return (replay ? replay->Nanoseconds() : SDL_GetTicksNS()) / 1000000;
	}

	void Synchronize(uint32_t now)
	{
		syncTime = now;
		syncFrame = info.TotalPlayedFrames - 1;
	}

	uint32_t FramesMs(uint32_t frames) const
	{
		return uint64_t(frames) * 1000 * info.FrameRateDiv / info.FrameRate;
	}

	bool Decode()
	{
		// The Bink demuxer can rewind. Decode dependencies in order rather
		// than assuming every frame in a movie is independently seekable.
		if (target < decoded)
		{
			if (av_seek_frame(file, 0, 0, AVSEEK_FLAG_BACKWARD) < 0)
				return false;
			avcodec_flush_buffers(decoder);
			decoded = 0;
		}
		while (decoded < target)
		{
			if (av_read_frame(file, packet) < 0)
				return false;
			int result = avcodec_send_packet(decoder, packet);
			av_packet_unref(packet);
			if (result < 0 || avcodec_receive_frame(decoder, image) < 0)
				return false;
			++decoded;
		}
		return true;
	}
};

extern "C" HBINK BinkOpen(const char* name, uint32_t)
{
	auto movie = std::make_unique<BINK>();
	if (!name || !movie->Open(name))
	{
		SDL_Log("bink: could not open %s", name ? name : "(null)");
		return nullptr;
	}
	return movie.release();
}

extern "C" void BinkClose(HBINK movie) { delete movie; }

extern "C" int32_t BinkDoFrame(HBINK b)
{
	if (!b->Decode())
	{
		SDL_Log("bink: decode failed at frame %u", b->target);
		return 1;
	}
	++b->info.TotalPlayedFrames;
	if (!b->syncTime)
		b->Synchronize(BINK::Milliseconds());
	return 0;
}

extern "C" void BinkNextFrame(HBINK b)
{
	if (b->target < b->info.TotalFrames)
		++b->target;
}

extern "C" int32_t BinkWait(HBINK b)
{
	if (!b->info.TotalPlayedFrames)
		return 0;
	const uint32_t now = BINK::Milliseconds();
	if (!b->syncTime)
		b->Synchronize(now);
	const uint32_t elapsed = now - b->syncTime, due = b->FramesMs(b->info.TotalPlayedFrames - b->syncFrame);
	if (elapsed < due)
		return 1;
	// Catch up by showing frames early, but not by more than two.
	if (elapsed - due > b->FramesMs(2))
		b->Synchronize(now);
	return 0;
}

struct Color
{
	int red, green, blue;
};

// Bink's conversion: BT.601 with 15 bits after the point, each part rounded towards zero. Its MMX code,
// unlike the other, has no limit for the brightest pixels.
static Color ToColor(int luma, int cb, int cr)
{
	constexpr int ONE = 1 << 15;
	const int light = (std::max(luma, 16) - 16) * 38154 / ONE;
	return {
		light + (cr - 128) * 52299 / ONE,
		light - (cr - 128) * 26639 / ONE - (cb - 128) * 12837 / ONE,
		light + (cb - 128) * 66101 / ONE,
	};
}

extern "C" int32_t BinkCopyToBuffer(HBINK b, void* dest, int32_t pitch, uint32_t height, uint32_t x, uint32_t y,
                                     uint32_t flags)
{
	if (!dest || !b->decoded || pitch <= 0 || (uint64_t(x) + b->info.Width) * 2 > uint32_t(pitch) ||
	    uint64_t(y) + b->info.Height > height)
		return 1;
	auto* src = b->image;
	if (src->format != AV_PIX_FMT_YUV420P && src->format != AV_PIX_FMT_YUVA420P)
		return 1;
	int red, green, blue; // bits for each
	switch (flags)
	{
	case BINKSURFACE565: red = 5, green = 6, blue = 5; break;
	case BINKSURFACE555: red = 5, green = 5, blue = 5; break;
	case BINKSURFACE4444: red = 4, green = 4, blue = 4; break;
	default: return 1;
	}
	auto part = [](int value, int bits) { return std::clamp(value, 0, 255) >> (8 - bits); };
	for (uint32_t row = 0; row < b->info.Height; ++row)
	{
		auto* to = reinterpret_cast<uint16_t*>(static_cast<uint8_t*>(dest) + size_t(y + row) * pitch) + x;
		const uint8_t* luma = src->data[0] + ptrdiff_t(row) * src->linesize[0];
		const uint8_t* cb = src->data[1] + ptrdiff_t(row / 2) * src->linesize[1];
		const uint8_t* cr = src->data[2] + ptrdiff_t(row / 2) * src->linesize[2];
		for (uint32_t column = 0; column < b->info.Width; ++column)
		{
			const Color color = ToColor(luma[column], cb[column / 2], cr[column / 2]);
			to[column] = part(color.red, red) << (green + blue) | part(color.green, green) << blue | part(color.blue, blue);
		}
	}
	return 0;
}

extern "C" void BinkGoto(HBINK b, uint32_t frame, int32_t)
{
	if (frame && frame <= b->info.TotalFrames)
	{
		b->target = frame;
		b->info.TotalPlayedFrames = 0;
		b->syncTime = 0;
	}
}
extern "C" void BinkGetSummary(HBINK b, BINKSUMMARY* summary) { *summary = b->info; }
extern "C" void BinkGetRealtime(HBINK b, BINKREALTIME* realtime, uint32_t)
{
	*realtime = {};
	if (b)
	{
		realtime->FrameNum = b->decoded;
		realtime->FramesTime = 1000ULL * b->info.FrameRateDiv / b->info.FrameRate;
	}
}
#else
extern "C" HBINK BinkOpen(const char* name, uint32_t)
{
	SDL_Log("bink: skipping movie %s (built without FFmpeg)", name ? name : "(null)");
	return nullptr;
}

extern "C" void BinkClose(HBINK) {}
extern "C" int32_t BinkDoFrame(HBINK) { return 0; }
extern "C" void BinkNextFrame(HBINK) {}
extern "C" int32_t BinkWait(HBINK) { return 0; }
extern "C" int32_t BinkCopyToBuffer(HBINK, void*, int32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return 0; }
extern "C" void BinkGoto(HBINK, uint32_t, int32_t) {}
extern "C" void BinkGetSummary(HBINK, BINKSUMMARY* summary) { *summary = {}; }
extern "C" void BinkGetRealtime(HBINK, BINKREALTIME* realtime, uint32_t) { *realtime = {}; }
#endif

// No asynchronous I/O or embedded sound tracks in these movies.
extern "C" void BinkService(HBINK) {}
extern "C" int32_t BinkSetSoundOnOff(HBINK, int32_t) { return 0; }
extern "C" int32_t BinkSoundUseDirectSound(void*) { return 1; }
