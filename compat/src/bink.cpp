// LHVideoPlayer drives the movie. BW1's Bink files contain video only, with
// music played separately by LHAudio. Decode synchronously, including seeks
// to the still frames used by the startup logos and loading screen tips.
#include <bink/bink.h>
#include <SDL3/SDL_log.h>

#ifdef BW1_FFMPEG
#include "frame_replay.h"
#include "platform.h"
#include <SDL3/SDL_timer.h>
#include <memory>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
}

struct BINK
{
	AVFormatContext* file = nullptr;
	AVCodecContext* decoder = nullptr;
	AVPacket* packet = av_packet_alloc();
	AVFrame* image = av_frame_alloc();
	SwsContext* conversion = nullptr;
	BINKSUMMARY info{};
	uint32_t target = 1, decoded = 0;
	// Bink keeps time in milliseconds, from a frame that was on time.
	uint32_t syncTime = 0, syncFrame = 0;

	~BINK()
	{
		sws_freeContext(conversion);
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

extern "C" int32_t BinkCopyToBuffer(HBINK b, void* dest, int32_t pitch, uint32_t height, uint32_t x, uint32_t y,
                                     uint32_t flags)
{
	if (!dest || !b->decoded || pitch <= 0 || (uint64_t(x) + b->info.Width) * 2 > uint32_t(pitch) ||
	    uint64_t(y) + b->info.Height > height)
		return 1;
	AVPixelFormat format;
	switch (flags)
	{
	case BINKSURFACE565: format = AV_PIX_FMT_RGB565; break;
	case BINKSURFACE555: format = AV_PIX_FMT_RGB555; break;
	case BINKSURFACE4444: format = AV_PIX_FMT_RGB444; break;
	default: return 1;
	}
	auto* src = b->image;
	b->conversion = sws_getCachedContext(b->conversion, src->width, src->height, AVPixelFormat(src->format),
	                                     b->info.Width, b->info.Height, format, SWS_POINT, nullptr, nullptr, nullptr);
	if (!b->conversion)
		return 1;
	uint8_t* data[4] = {static_cast<uint8_t*>(dest) + size_t(y) * pitch + x * 2};
	int strides[4] = {pitch};
	return sws_scale(b->conversion, src->data, src->linesize, 0, src->height, data, strides) == int(b->info.Height) ? 0 : 1;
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
