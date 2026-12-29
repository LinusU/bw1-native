// QSound QMixer (QSWaveMix) API on SDL3 audio.
//
// One SDL audio stream on the default playback device is fed by a software mixer that runs on SDL's
// audio thread. Each channel holds a queue of waves, and the front of the queue is the one playing.
// Completion notifications are queued by the mixer and delivered from QSWaveMixPump, on the thread that
// calls it. Stop notifications are delivered before the call that stopped the wave returns. No lock is
// held meanwhile. Waves are decoded to 16-bit PCM on open and resampled
// linearly while mixing.
#include "frame_replay.h"
#include "kernel_object.h"
#include <SDL3/SDL.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "Qmixer.h"
#ifdef BW1_UNREAL_BRIDGE
#include "bridge.h"
#include "extra.h"
#endif

// Decodes an MPEG wave to interleaved 16-bit PCM and its format (qmixer_mpeg.cpp).
bool QMixDecodeMpeg(const uint8_t* data, DWORD bytes, WAVEFORMATEX* format, std::vector<int16_t>* pcm);

// Decoded PCM shared by every MIXWAVE that refers to it. Samples are interleaved 16-bit; 8-bit input
// is widened on load.
struct QMixWaveData
{
	std::vector<int16_t> samples;
	DWORD                frames;
};

namespace
{
const float    kFullVolume = 32768.0f; // LHAudio sends volumes up to 127 * 258 = 32766
const DWORD    kOutputChannels = 2;
const double   kPi = 3.14159265358979323846;

struct Notification
{
	QMIX_PLAY_CALLBACK callback;
	DWORD              channel;
	MIXWAVE*           wave; // NULL once the wave has been freed
	unsigned long     user;
};

struct Entry
{
	MIXWAVE*           wave;
	double             pos;          // next source frame to read
	long               loopsLeft;    // loop repeats still to play; -1 forever
	DWORD              loopStart;    // loop region in source frames, empty when loopEnd == loopStart
	DWORD              loopEnd;
	bool               stopAtLoopEnd; // STOP_FINISHLASTLOOP: finish at the end of the current loop
	QMIX_PLAY_CALLBACK callback;
	unsigned long      user;
	bool               notifyStop;   // QMIX_PLAY_NOTIFYSTOP: also notify when stopped early
};

struct Channel
{
	DWORD             type;        // QMIX_CHANNELTYPE_* bits; the 3D bit enables positional gains
	bool              paused;
	float             volume;      // current level, moves toward target at panRate
	float             target;
	DWORD             panRate;     // milliseconds for a full-scale volume change, 0 = immediate
	DWORD             frequency;   // playback rate in Hz, 0 = each wave's own rate
	bool              hasDistances;
	QMIX_DISTANCES    distances;
	bool              hasPolar;    // position is polar and relative to the listener
	QSPOLAR           polar;
	bool              hasWorld;    // position is in world space
	QSVECTOR          world;
	std::deque<Entry> queue;       // front() is the playing entry
};

struct Listener
{
	QSVECTOR position;
	QSVECTOR front;
	QSVECTOR up;
	float    rolloff;
};
} // namespace

struct HQMIXER__
{
	std::mutex                lock; // guards everything below; held by the audio thread while mixing
	SDL_AudioStream*          stream;
	DWORD                     rate;
	bool                      active;
	bool                      mono;      // QMIX_SPEAKERS_MONO: centred, no panning
	bool                      flipOutput; // QMIX_OPTIONS_FLIPOUTPUT
	Listener                  listener;
	std::vector<Channel>      channels;
	std::vector<Notification> pending;
	std::vector<float>        mixBuffer;
	std::deque<float>         aside; // what is mixed already, of sounds that have been stopped

	// Frame replays have no device. They follow the original's: a ring of one second which a thread
	// refills every 50 ms, as does each pump and each play.
	bool                      playing;   // the ring is stopped while no channel plays
	uint64_t                  playedAt;  // when it was started, in nanoseconds
	uint64_t                  playFrame; // and from which frame
	uint64_t                  writeFrame;
	uint64_t                  aheadMs;   // how much of it is mixed ahead of the device
	uint64_t                  refilledMs;
	uint64_t                  silentMs;  // added up since the last sound
	uint64_t                  refillAt;
};

namespace
{
MMRESULT                 g_lastError = MMSYSERR_NOERROR;
std::atomic<HQMIXER__*> g_session{nullptr}; // the session QSWaveMixPump delivers for

MMRESULT Fail(MMRESULT error)
{
	g_lastError = error;
	return error;
}

Channel* FindChannel(HQMIXER__* mixer, DWORD index)
{
	return index < mixer->channels.size() ? &mixer->channels[index] : nullptr;
}

// --- Notifications -------------------------------------------------------------------------------

// Records that an entry was stopped early. Only entries that asked for NOTIFYSTOP are reported.
void QueueStop(HQMIXER__* mixer, DWORD index, const Entry& entry, MIXWAVE* wave)
{
	if (entry.callback != NULL && entry.notifyStop)
	{
		mixer->pending.push_back(Notification{entry.callback, index, wave, entry.user});
	}
}

// Removes the playing entry after it ran to its end. Completion is always reported.
void FinishFront(HQMIXER__* mixer, DWORD index)
{
	Channel& ch = mixer->channels[index];
	const Entry& entry = ch.queue.front();
	if (entry.callback != NULL)
	{
		mixer->pending.push_back(Notification{entry.callback, index, entry.wave, entry.user});
	}
	ch.queue.pop_front();
}

// Stops the playing entry and drops it.
void StopFront(HQMIXER__* mixer, DWORD index)
{
	Channel& ch = mixer->channels[index];
	if (!ch.queue.empty())
	{
		QueueStop(mixer, index, ch.queue.front(), ch.queue.front().wave);
		ch.queue.pop_front();
	}
}

// Drops every queued entry, keeping the playing one when keepPlaying is set.
void ClearQueue(HQMIXER__* mixer, DWORD index, bool keepPlaying)
{
	Channel& ch = mixer->channels[index];
	size_t first = (keepPlaying && !ch.queue.empty()) ? 1 : 0;
	for (size_t i = first; i < ch.queue.size(); ++i)
	{
		QueueStop(mixer, index, ch.queue[i], ch.queue[i].wave);
	}
	ch.queue.erase(ch.queue.begin() + first, ch.queue.end());
}

// --- Mixing (audio thread, lock held) ------------------------------------------------------------

struct Vec3
{
	double x, y, z;
};

Vec3 ToVec(const QSVECTOR& v)
{
	return Vec3{v.x, v.y, v.z};
}

Vec3 Sub(const Vec3& a, const Vec3& b)
{
	return Vec3{a.x - b.x, a.y - b.y, a.z - b.z};
}

double Dot(const Vec3& a, const Vec3& b)
{
	return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vec3 Cross(const Vec3& a, const Vec3& b)
{
	return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vec3 Normalize(const Vec3& v)
{
	double length = std::sqrt(Dot(v, v));
	return length > 0.0 ? Vec3{v.x / length, v.y / length, v.z / length} : v;
}

// Moves the channel level toward its target, one output frame at a time.
float Ramp(float current, float target, DWORD rate, DWORD panRateMs)
{
	if (current == target || panRateMs == 0)
	{
		return target;
	}
	float step = kFullVolume / (panRateMs * (float)rate / 1000.0f);
	if (current < target)
	{
		return std::min(target, current + step);
	}
	return std::max(target, current - step);
}

// Applies the loop region and the end of the wave to e.pos. Returns false once the entry is finished.
bool Wrap(Entry& e, DWORD frames)
{
	if (frames == 0)
	{
		return false;
	}
	bool region = e.loopEnd > e.loopStart;
	if (region && e.pos >= e.loopEnd)
	{
		if (e.stopAtLoopEnd)
		{
			return false;
		}
		if (e.loopsLeft != 0)
		{
			if (e.loopsLeft > 0)
			{
				--e.loopsLeft;
			}
			e.pos = e.loopStart + (e.pos - e.loopEnd);
			return true;
		}
	}
	if (e.pos >= frames)
	{
		if (!region && e.loopsLeft != 0 && !e.stopAtLoopEnd)
		{
			if (e.loopsLeft > 0)
			{
				--e.loopsLeft;
			}
			e.pos -= frames;
			return true;
		}
		return false;
	}
	return true;
}

// Linear interpolation at a fractional source position. Mono waves feed both output channels.
void ReadFrame(const MIXWAVE* wave, const QMixWaveData* data, double pos, float out[2])
{
	DWORD channels = wave->pcm.wf.nChannels;
	DWORD index = (DWORD)pos;
	float frac = (float)(pos - index);
	DWORD next = index + 1 < data->frames ? index + 1 : index;
	for (DWORD c = 0; c < kOutputChannels; ++c)
	{
		DWORD source = channels == 2 ? c : 0;
		float a = data->samples[index * channels + source];
		float b = data->samples[next * channels + source];
		out[c] = (a + (b - a) * frac) / 32768.0f;
	}
}

// Distance law: full level inside minDistance, then inverse falloff with the scale and rolloff.
double Attenuation(const Listener& listener, const QMIX_DISTANCES& d, double distance)
{
	double minimum = d.minDistance > 0 ? d.minDistance : 1.0;
	if (distance <= minimum)
	{
		return 1.0;
	}
	double clamped = (d.maxDistance > minimum && distance > d.maxDistance) ? d.maxDistance : distance;
	double k = (d.scale > 0 ? d.scale : 1.0) * listener.rolloff;
	return minimum / (minimum + k * (clamped - minimum));
}

struct Gains
{
	float left;
	float right;
};

// Per-channel output gains from distance and the listener's frame. Positions are polar in the game's
// own convention (azimuth 0 = front, 90 = right; elevation 0 = level), and world positions are
// projected onto the listener's right (front x up), front and up axes, so both agree.
Gains ChannelGains(const HQMIXER__* mixer, const Channel& ch)
{
	Gains gains = {1.0f, 1.0f};
	if (!ch.hasPolar && !ch.hasWorld)
	{
		return gains;
	}

	double right = 0.0;
	double front = 0.0;
	double distance = 0.0;
	if (ch.hasPolar)
	{
		double azimuth = ch.polar.azimuth * kPi / 180.0;
		double elevation = ch.polar.elevation * kPi / 180.0;
		distance = ch.polar.range;
		right = distance * std::cos(elevation) * std::sin(azimuth);
		front = distance * std::cos(elevation) * std::cos(azimuth);
	}
	else
	{
		const Listener& l = mixer->listener;
		Vec3 f = Normalize(ToVec(l.front));
		Vec3 r = Normalize(Cross(f, Normalize(ToVec(l.up))));
		Vec3 rel = Sub(ToVec(ch.world), ToVec(l.position));
		distance = std::sqrt(Dot(rel, rel));
		right = Dot(rel, r);
		front = Dot(rel, f);
	}

	if ((ch.type & QMIX_CHANNELTYPE_3D) && ch.hasDistances)
	{
		float attenuation = (float)Attenuation(mixer->listener, ch.distances, distance);
		gains.left *= attenuation;
		gains.right *= attenuation;
	}
	if (!mixer->mono)
	{
		// Constant-power pan: -1 is full left, +1 full right, centre is unity on both sides.
		double horizontal = std::sqrt(right * right + front * front);
		double pan = horizontal > 0.0 ? right / horizontal : 0.0;
		double angle = (pan + 1.0) * kPi / 4.0;
		gains.left *= (float)std::min(1.0, std::sqrt(2.0) * std::cos(angle));
		gains.right *= (float)std::min(1.0, std::sqrt(2.0) * std::sin(angle));
	}
	return gains;
}

void MixChannel(HQMIXER__* mixer, DWORD index, float* out, DWORD frames)
{
	Channel& ch = mixer->channels[index];
	Gains gains = ChannelGains(mixer, ch);
	for (DWORD i = 0; i < frames && !ch.queue.empty(); ++i)
	{
		Entry& e = ch.queue.front();
		const MIXWAVE* wave = e.wave;
		if (!Wrap(e, wave->data->frames))
		{
			FinishFront(mixer, index);
			--i; // the next entry starts on this output frame
			continue;
		}

		float sample[2];
		ReadFrame(wave, wave->data, e.pos, sample);
		ch.volume = Ramp(ch.volume, ch.target, mixer->rate, ch.panRate);
		float level = ch.volume / kFullVolume;
		out[2 * i] += sample[0] * level * gains.left;
		out[2 * i + 1] += sample[1] * level * gains.right;

		double rate = ch.frequency != 0 ? ch.frequency : wave->pcm.wf.nSamplesPerSec;
		e.pos += rate / mixer->rate;
	}
}

void Mix(HQMIXER__* mixer, float* out, DWORD frames)
{
	std::fill(out, out + frames * kOutputChannels, 0.0f);
	if (!mixer->active)
	{
		mixer->aside.clear();
		return;
	}
	const size_t aside = std::min<size_t>(mixer->aside.size(), frames * kOutputChannels);
	std::copy_n(mixer->aside.begin(), aside, out);
	mixer->aside.erase(mixer->aside.begin(), mixer->aside.begin() + aside);
	for (DWORD index = 0; index < mixer->channels.size(); ++index)
	{
		Channel& ch = mixer->channels[index];
		if (ch.queue.empty())
		{
			ch.volume = ch.target;
		}
		else if (!ch.paused)
		{
			MixChannel(mixer, index, out, frames);
		}
	}
	for (DWORD i = 0; i < frames; ++i)
	{
		float* frame = out + i * kOutputChannels;
		if (mixer->flipOutput)
		{
			std::swap(frame[0], frame[1]);
		}
		frame[0] = std::max(-1.0f, std::min(1.0f, frame[0]));
		frame[1] = std::max(-1.0f, std::min(1.0f, frame[1]));
	}
}

void SDLCALL MixCallback(void* userdata, SDL_AudioStream* stream, int additional, int total)
{
	(void)total;
	HQMIXER__* mixer = static_cast<HQMIXER__*>(userdata);
	if (additional <= 0)
	{
		return;
	}
	DWORD frames = (DWORD)additional / (kOutputChannels * sizeof(float));
	std::lock_guard<std::mutex> guard(mixer->lock);
	mixer->mixBuffer.resize(frames * kOutputChannels);
	Mix(mixer, mixer->mixBuffer.data(), frames);
	SDL_PutAudioStreamData(stream, mixer->mixBuffer.data(), frames * kOutputChannels * sizeof(float));
}

// --- Wave loading --------------------------------------------------------------------------------

uint32_t ReadLE32(const uint8_t* p)
{
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint16_t ReadLE16(const uint8_t* p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

// A RIFF wave's format, the bytes after it (ADPCM coefficients, MPEG), and its data chunk.
struct SourceWave
{
	WAVEFORMATEX         format;
	std::vector<uint8_t> extension; // cbSize bytes after the basic WAVEFORMATEX fields
	const uint8_t*       data;
	DWORD                bytes;
	DWORD                factSamples; // 0 when there is no fact chunk
};

// Finds the fmt, fact and data chunks of a RIFF/WAVE image. Chunks running past the end are truncated.
bool ParseRiff(const uint8_t* bytes, size_t length, SourceWave* src)
{
	if (bytes == NULL || length < 12 || memcmp(bytes, "RIFF", 4) != 0 || memcmp(bytes + 8, "WAVE", 4) != 0)
	{
		return false;
	}
	bool haveFormat = false;
	bool haveData = false;
	src->factSamples = 0;
	size_t pos = 12;
	while (pos + 8 <= length)
	{
		size_t size = ReadLE32(bytes + pos + 4);
		const uint8_t* body = bytes + pos + 8;
		size_t available = length - (pos + 8);
		if (size > available)
		{
			size = available;
		}
		if (memcmp(bytes + pos, "fmt ", 4) == 0 && size >= 16)
		{
			memset(&src->format, 0, sizeof(src->format));
			src->format.wFormatTag = ReadLE16(body);
			src->format.nChannels = ReadLE16(body + 2);
			src->format.nSamplesPerSec = ReadLE32(body + 4);
			src->format.nAvgBytesPerSec = ReadLE32(body + 8);
			src->format.nBlockAlign = ReadLE16(body + 12);
			src->format.wBitsPerSample = ReadLE16(body + 14);
			src->format.cbSize = size >= 18 ? ReadLE16(body + 16) : 0;
			size_t extension = size >= 18 ? std::min((size_t)src->format.cbSize, size - 18) : 0;
			src->extension.assign(body + 18, body + 18 + extension);
			haveFormat = true;
		}
		else if (memcmp(bytes + pos, "fact", 4) == 0 && size >= 4)
		{
			src->factSamples = ReadLE32(body);
		}
		else if (memcmp(bytes + pos, "data", 4) == 0)
		{
			src->data = body;
			src->bytes = (DWORD)size;
			haveData = true;
		}
		pos += 8 + size + (size & 1);
	}
	return haveFormat && haveData;
}

// Wraps decoded 16-bit interleaved samples in a MIXWAVE. A fact chunk trims the decoded length.
MIXWAVE* NewWave(WORD channels, DWORD rate, std::vector<int16_t>& samples, DWORD factSamples)
{
	if (channels == 0 || rate == 0)
	{
		return NULL;
	}
	size_t frames = samples.size() / channels;
	if (factSamples != 0 && factSamples < frames)
	{
		frames = factSamples;
	}
	QMixWaveData* data = new QMixWaveData();
	data->frames = (DWORD)frames;
	data->samples.assign(samples.begin(), samples.begin() + frames * channels);

	MIXWAVE* wave = new MIXWAVE();
	memset(wave, 0, sizeof(*wave));
	wave->pcm.wf.wFormatTag = WAVE_FORMAT_PCM;
	wave->pcm.wf.nChannels = channels;
	wave->pcm.wf.nSamplesPerSec = rate;
	wave->pcm.wf.nBlockAlign = (WORD)(channels * 2);
	wave->pcm.wf.nAvgBytesPerSec = rate * wave->pcm.wf.nBlockAlign;
	wave->pcm.wf.wBitsPerSample = 16;
	wave->pcm.wBitsPerSample = 16;
	wave->data = data;
	return wave;
}

// Microsoft ADPCM (WAVE_FORMAT_ADPCM) to 16-bit PCM. Each block starts with a predictor index, a
// step delta, and two history samples per channel; the rest of the block is 4-bit residuals.
bool DecodeAdpcm(const SourceWave& src, std::vector<int16_t>& out, WORD* channels)
{
	static const int kAdaptation[16] = {230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230};
	static const int kDefaultCoef[7][2] = {{256, 0}, {512, -256}, {0, 0}, {192, 64}, {240, 0}, {460, -208}, {392, -232}};

	int ch = src.format.nChannels;
	int blockAlign = src.format.nBlockAlign;
	if (ch < 1 || ch > 2 || blockAlign < 7 * ch || src.extension.size() < 4)
	{
		return false;
	}
	const uint8_t* ext = src.extension.data();
	int samplesPerBlock = ReadLE16(ext);
	int numCoef = ReadLE16(ext + 2);
	if (samplesPerBlock < 2)
	{
		return false;
	}
	int coef[7][2];
	memcpy(coef, kDefaultCoef, sizeof(coef));
	for (int i = 0; i < numCoef && i < 7 && src.extension.size() >= (size_t)(8 + 4 * i); ++i)
	{
		coef[i][0] = (int16_t)ReadLE16(ext + 4 + 4 * i);
		coef[i][1] = (int16_t)ReadLE16(ext + 6 + 4 * i);
	}

	*channels = (WORD)ch;
	size_t blocks = ((size_t)src.bytes + blockAlign - 1) / blockAlign;
	std::vector<int> frame(samplesPerBlock * ch);
	for (size_t b = 0; b < blocks; ++b)
	{
		const uint8_t* blk = src.data + b * blockAlign;
		size_t n = std::min((size_t)blockAlign, (size_t)src.bytes - b * blockAlign);
		if (n < (size_t)7 * ch)
		{
			break;
		}
		int predictor[2], delta[2], s1[2], s2[2];
		for (int c = 0; c < ch; ++c)
		{
			predictor[c] = std::min((int)blk[c], 6);
			delta[c] = (int16_t)ReadLE16(blk + ch + 2 * c);
			s1[c] = (int16_t)ReadLE16(blk + 3 * ch + 2 * c);
			s2[c] = (int16_t)ReadLE16(blk + 5 * ch + 2 * c);
			frame[c] = s2[c]; // the two header samples come out first, older one first
			frame[ch + c] = s1[c];
		}

		// Residuals alternate between channels, high nibble first.
		size_t total = (size_t)(samplesPerBlock - 2) * ch;
		size_t decodedFrames = 2;
		for (size_t k = 0; k < total; ++k)
		{
			size_t index = 7 * ch + k / 2;
			if (index >= n)
			{
				break;
			}
			int raw = (k % 2 == 0) ? (blk[index] >> 4) : (blk[index] & 0xF);
			int c = (int)(k % ch);
			int residual = raw >= 8 ? raw - 16 : raw;
			int predicted = (s1[c] * coef[predictor[c]][0] + s2[c] * coef[predictor[c]][1]) >> 8;
			int value = std::max(-32768, std::min(32767, predicted + residual * delta[c]));
			s2[c] = s1[c];
			s1[c] = value;
			delta[c] = std::max(16, std::min(32767, (kAdaptation[raw] * delta[c]) >> 8));
			frame[(2 + k / ch) * ch + c] = value;
			if (c == ch - 1)
			{
				decodedFrames = 3 + k / ch;
			}
		}
		for (size_t i = 0; i < decodedFrames * ch; ++i)
		{
			out.push_back((int16_t)frame[i]);
		}
	}
	return true;
}

// Builds a MIXWAVE from a parsed wave. Formats the game uses are decoded here; anything else is loud.
MIXWAVE* MakeWave(const SourceWave& src)
{
	std::vector<int16_t> samples;
	switch (src.format.wFormatTag)
	{
	case WAVE_FORMAT_PCM:
	{
		if (src.format.wBitsPerSample != 8 && src.format.wBitsPerSample != 16)
		{
			BW1_UNIMPLEMENTED("QMixer PCM wave with a bit depth other than 8 or 16");
		}
		if (src.format.nChannels != 1 && src.format.nChannels != 2)
		{
			BW1_UNIMPLEMENTED("QMixer PCM wave with more than two channels");
		}
		DWORD bytesPerSample = src.format.wBitsPerSample / 8;
		DWORD count = src.bytes / bytesPerSample;
		samples.resize(count);
		for (DWORD i = 0; i < count; ++i)
		{
			if (bytesPerSample == 1)
			{
				samples[i] = (int16_t)((src.data[i] - 128) << 8);
			}
			else
			{
				samples[i] = (int16_t)ReadLE16(src.data + 2 * i);
			}
		}
		return NewWave(src.format.nChannels, src.format.nSamplesPerSec, samples, 0);
	}
	case WAVE_FORMAT_ADPCM:
	{
		WORD channels = 0;
		if (!DecodeAdpcm(src, samples, &channels))
		{
			return NULL;
		}
		return NewWave(channels, src.format.nSamplesPerSec, samples, src.factSamples);
	}
	case WAVE_FORMAT_MPEG:
	case WAVE_FORMAT_MPEGLAYER3:
	{
		WAVEFORMATEX decoded;
		memset(&decoded, 0, sizeof(decoded));
		if (!QMixDecodeMpeg(src.data, src.bytes, &decoded, &samples))
		{
			return NULL;
		}
		return NewWave(decoded.nChannels, decoded.nSamplesPerSec, samples, src.factSamples);
	}
	default:
		BW1_UNIMPLEMENTED("QMixer wave format other than PCM, MS-ADPCM and MPEG");
	}
}

bool ReadWholeFile(const char* name, std::vector<uint8_t>& bytes)
{
	std::string path(name);
	for (char& c : path)
	{
		if (c == '\\')
		{
			c = '/';
		}
	}
	FILE* file = fopen(path.c_str(), "rb");
	if (file == NULL)
	{
		return false;
	}
	uint8_t buffer[65536];
	size_t count;
	while ((count = fread(buffer, 1, sizeof(buffer), file)) > 0)
	{
		bytes.insert(bytes.end(), buffer, buffer + count);
	}
	fclose(file);
	return true;
}

const char* ErrorName(MMRESULT error)
{
	switch (error)
	{
	case MMSYSERR_NOERROR:
		return "no error";
	case MMSYSERR_ERROR:
		return "unspecified error";
	case MMSYSERR_INVALHANDLE:
		return "invalid handle";
	case MMSYSERR_NODRIVER:
		return "no audio device";
	case MMSYSERR_NOMEM:
		return "out of memory";
	case MMSYSERR_NOTSUPPORTED:
		return "not supported";
	case MMSYSERR_INVALFLAG:
		return "invalid flag";
	case MMSYSERR_INVALPARAM:
		return "invalid parameter";
	default:
		return "unknown error";
	}
}
} // namespace

namespace
{
// Return addresses of QMixer.dll's clock reads: when it starts its thread, when that wakes, when it is
// asked for a channel's parameters and when the ring is refilled, which playing a sound does first.
const uint32_t kReadByInit = 0x1802d4ed;
const uint32_t kReadByRefill = 0x1802d5b8;
const uint32_t kReadByGetParams = 0x180019eb;
const uint32_t kReadByPlay = 0x18027508;
// Where it plays and stops the ring's DirectSound buffer.
const uint32_t kDevicePlay = 0x1802897b;
const uint32_t kDeviceStop = 0x18028bdd;
const uint64_t kRefillPeriod = 50000000;
const uint64_t kFirstLatencyMs = 200;
const uint64_t kLatencyMs = 100;
const uint64_t kSilenceMs = 1000;

// The game decodes a sound just before it asks about a channel for it, which takes the original far longer.
// A replay's clock only shows that through the DLL's own reads.
void WaitForRead(uint32_t caller)
{
	if (auto* replay = bw1::FrameReplay::Get())
	{
		replay->AwaitMoment(caller);
	}
}

// When the original played or stopped its device, which it did some time after mixing. The ring's position
// counts from then.
uint64_t DeviceTime(uint32_t call)
{
	auto*          replay = bw1::FrameReplay::Get();
	const uint64_t now = replay->Nanoseconds();
	const uint64_t mixing = 10000000;
	uint64_t       time = UINT64_MAX;
	for (auto thread : {bw1::FrameReplay::kFirst, bw1::FrameReplay::kTimers, bw1::FrameReplay::kMixer,
	                    bw1::FrameReplay::kWorker})
	{
		if (const uint64_t next = replay->NextMoment(call, thread))
		{
			time = std::min(time, next);
		}
	}
	return time - now < mixing ? time : now;
}

// Calls the callbacks of everything queued, with no lock held.
void Notify(HQMIXER__* mixer)
{
	std::vector<Notification> ready;
	{
		std::lock_guard<std::mutex> guard(mixer->lock);
		ready.swap(mixer->pending);
	}
	for (const Notification& n : ready)
	{
		if (n.callback != NULL)
		{
			n.callback((int)n.channel, n.wave, n.user);
		}
	}
}

// Brings the ring of a frame replay up to now. A sound ends when its last frame has been mixed, so how
// far ahead that happens decides when the game notices.
void Refill(HQMIXER__* mixer)
{
	auto* replay = bw1::FrameReplay::Get();
	if (!replay)
	{
		return;
	}
	std::lock_guard<std::mutex> guard(mixer->lock);
	auto sounding = [&] {
		return mixer->active && std::any_of(mixer->channels.begin(), mixer->channels.end(),
		                                    [](const Channel& ch) { return !ch.queue.empty() && !ch.paused; });
	};
	// Positions are kept in whole blocks of 16 bytes.
	const uint64_t block = 4;
	const uint64_t ring = mixer->rate / block * block;
	// It starts out cautious, then cuts its latency little by little.
	if (replay->TickMs() - mixer->refilledMs > 5 && mixer->playing && mixer->aheadMs > kLatencyMs)
	{
		--mixer->aheadMs;
	}
	mixer->refilledMs = replay->TickMs();
	const uint64_t ahead = mixer->aheadMs * mixer->rate / 1000;
	const uint64_t deviceAhead = mixer->rate / 100;
	auto align = [&](uint64_t frame) { return (frame + block - 1) / block * block; };
	auto mix = [&](uint64_t frames) {
		mixer->mixBuffer.resize(frames * kOutputChannels);
		Mix(mixer, mixer->mixBuffer.data(), (DWORD)frames);
		mixer->writeFrame = (mixer->writeFrame + frames) % ring;
	};
	auto played = [&](uint64_t time) {
		const uint64_t ns = std::max(time, mixer->playedAt) - mixer->playedAt;
		return mixer->playFrame + ns / 1000000000 * mixer->rate + ns % 1000000000 * mixer->rate / 1000000000;
	};
	bool mixed = false;
	if (mixer->playing)
	{
		const uint64_t end = align((played(replay->Nanoseconds()) + deviceAhead) % ring) + ahead;
		if (const uint64_t frames = (end + ring - mixer->writeFrame) % ring)
		{
			mix(frames);
			mixed = true;
		}
	}
	else if (sounding())
	{
		mixer->writeFrame = align(mixer->playFrame) % ring;
		mix(ahead);
		mixed = true;
		mixer->playedAt = DeviceTime(kDevicePlay);
		mixer->playing = true;
	}
	// The device is stopped after a number of silent refills. Stopping doesn't clear the count, so a very
	// short sound can stop it again at once.
	if (mixed)
	{
		mixer->silentMs = sounding() ? 0 : mixer->silentMs + mixer->aheadMs;
	}
	if (mixed && mixer->silentMs >= kSilenceMs)
	{
		mixer->playing = false;
		mixer->playFrame = played(DeviceTime(kDeviceStop)) % ring;
	}
}

// The mixer's thread in a frame replay.
DWORD RunReplayMixer()
{
	auto* replay = bw1::FrameReplay::Get();
	for (;;)
	{
		bw1::ReplayWorkerUntil([] {
			HQMIXER__* mixer = g_session.load();
			return mixer ? mixer->refillAt : UINT64_MAX;
		});
		HQMIXER__* mixer = g_session.load();
		Refill(mixer);
		Notify(mixer);
		const uint64_t recorded = replay->NextMoment(kReadByRefill, bw1::FrameReplay::kMixer);
		mixer->refillAt = recorded ? recorded : replay->Nanoseconds() + kRefillPeriod;
	}
}
} // namespace

// --- Session ---------------------------------------------------------------------------------------

HQMIXER QSWaveMixInitEx(QMIXCONFIG* config)
{
	if (config == NULL || config->dwSamplingRate < 8000 || config->dwSamplingRate > 192000 ||
	    config->iChannels <= 0)
	{
		Fail(MMSYSERR_INVALPARAM);
		return NULL;
	}
	if (config->dwFlags & QMIX_CONFIG_USEPRIMARY)
	{
		BW1_UNIMPLEMENTED("QMIX_CONFIG_USEPRIMARY: DirectSound primary buffer output");
	}
	// PLAYSILENCE needs no handling: the device stream always runs. LEFTCOORDS and GLOBALROLLOFF
	// need none either: the pan frame is the listener's right = front x up for every channel, and
	// the listener rolloff already applies to all channels. The DirectSound object, GUID, window and
	// latency fields are DirectSound tuning and are ignored.

	// BW1_NO_AUDIO selects SDL's dummy driver: the mixer still runs at real time, nothing is heard.
	const bool replay = bw1::FrameReplay::Get() != nullptr;
	if (!replay && getenv("BW1_NO_AUDIO") != NULL)
	{
		SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
	}
	if (!replay && !SDL_InitSubSystem(SDL_INIT_AUDIO))
	{
		fprintf(stderr, "QSWaveMixInitEx: SDL audio init failed: %s\n", SDL_GetError());
		Fail(MMSYSERR_NODRIVER);
		return NULL;
	}

	HQMIXER__* mixer = new HQMIXER__();
	mixer->rate = config->dwSamplingRate;
	mixer->active = true;
	mixer->mono = false;
	mixer->flipOutput = false;
	mixer->listener.position = QSVECTOR{0.0f, 0.0f, 0.0f};
	mixer->listener.front = QSVECTOR{0.0f, 1.0f, 0.0f};
	mixer->listener.up = QSVECTOR{0.0f, 0.0f, 1.0f};
	mixer->listener.rolloff = 1.0f;
	mixer->channels.resize(config->iChannels);
	for (Channel& ch : mixer->channels)
	{
		ch.type = QMIX_CHANNELTYPE_2D | QMIX_CHANNELTYPE_QSOUND;
		ch.paused = false;
		ch.volume = ch.target = kFullVolume;
		ch.panRate = 0;
		ch.frequency = 0;
		ch.hasDistances = false;
		ch.hasPolar = false;
		ch.hasWorld = false;
	}

	if (replay)
	{
		auto* clock = bw1::FrameReplay::Get();
		clock->RunUntil(clock->NextMoment(kReadByInit, bw1::FrameReplay::kFirst));
		mixer->refillAt = clock->Nanoseconds() + kRefillPeriod;
		mixer->aheadMs = kFirstLatencyMs;
		g_session.store(mixer);
		static bool started = false;
		if (!started)
		{
			started = true;
			CloseHandle(bw1::StartThread(RunReplayMixer, 0));
		}
		return mixer;
	}

	SDL_AudioSpec spec;
	spec.format = SDL_AUDIO_F32;
	spec.channels = (int)kOutputChannels;
	spec.freq = (int)mixer->rate;
	mixer->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, MixCallback, mixer);
	if (mixer->stream == NULL)
	{
		fprintf(stderr, "QSWaveMixInitEx: cannot open audio device: %s\n", SDL_GetError());
		delete mixer;
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
		Fail(MMSYSERR_NODRIVER);
		return NULL;
	}
	SDL_ResumeAudioStreamDevice(mixer->stream);
	g_session.store(mixer);
	return mixer;
}

MMRESULT QSWaveMixGetLastError(void)
{
	return g_lastError;
}

MMRESULT QSWaveMixGetErrorText(MMRESULT error, char* text, UINT text_size)
{
	if (text == NULL || text_size == 0)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	snprintf(text, text_size, "QMixer error %u: %s", (unsigned)error, ErrorName(error));
	return MMSYSERR_NOERROR;
}

MMRESULT QSWaveMixActivate(HQMIXER mixer, BOOL active)
{
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	{
		std::lock_guard<std::mutex> guard(mixer->lock);
		mixer->active = active != FALSE; // inactive sessions output silence and hold their playback
	}
	Refill(mixer);
	Notify(mixer);
	return MMSYSERR_NOERROR;
}

MMRESULT QSWaveMixSetOptions(HQMIXER mixer, DWORD options, LPVOID reserved)
{
	(void)reserved;
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	if (options & QMIX_OPTIONS_DOPPLER)
	{
		BW1_UNIMPLEMENTED("QMIX_OPTIONS_DOPPLER: Doppler pitch shift");
	}
	if (options & ~(QMIX_OPTIONS_CROSSOVER | QMIX_OPTIONS_REAR | QMIX_OPTIONS_FLIPOUTPUT))
	{
		return Fail(MMSYSERR_INVALFLAG);
	}
	// CROSSOVER and REAR route audio to subwoofer and rear speakers. The output here is stereo or
	// mono, so they have nothing to route and are accepted without effect.
	std::lock_guard<std::mutex> guard(mixer->lock);
	mixer->flipOutput = (options & QMIX_OPTIONS_FLIPOUTPUT) != 0;
	return MMSYSERR_NOERROR;
}

MMRESULT QSWaveMixSetSpeakerPlacement(HQMIXER mixer, DWORD placement)
{
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	if (placement == QMIX_SPEAKERS_QUAD)
	{
		BW1_UNIMPLEMENTED("QMIX_SPEAKERS_QUAD: four-speaker output");
	}
	if (placement != QMIX_SPEAKERS_MONO && placement != QMIX_SPEAKERS_STEREO)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	std::lock_guard<std::mutex> guard(mixer->lock);
	mixer->mono = placement == QMIX_SPEAKERS_MONO;
	return MMSYSERR_NOERROR;
}

MMRESULT QSWaveMixOpenChannel(HQMIXER mixer, DWORD channel, DWORD flags)
{
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	// Channels are allocated by QSWaveMixInitEx, so opening only checks the index.
	if (flags & QMIX_OPENALL)
	{
		return MMSYSERR_NOERROR;
	}
	return FindChannel(mixer, channel) != NULL ? MMSYSERR_NOERROR : Fail(MMSYSERR_INVALPARAM);
}

void QSWaveMixCloseSession(HQMIXER mixer)
{
	if (mixer == NULL)
	{
		return;
	}
	HQMIXER__* expected = mixer;
	g_session.compare_exchange_strong(expected, nullptr);
	// Destroying the stream stops the audio callback before it returns. Notifications still queued
	// are dropped; the game frees its waves before closing.
	if (mixer->stream)
	{
		SDL_DestroyAudioStream(mixer->stream);
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
	}
	delete mixer;
}

void QSWaveMixPump(void)
{
	HQMIXER__* mixer = g_session.load();
	if (mixer == NULL)
	{
		return;
	}
	// The game pumps from a timer's callback, which the original reached a little after the timer was due. It
	// only read the clock then if a sound was playing. Waiting for the read of a later time instead would hold
	// up the other timers, and make this one late from then on.
	if (auto* replay = bw1::FrameReplay::Get())
	{
		const auto [due, following] = bw1::ReplayTimerDue();
		const uint64_t read = replay->NextMoment(kReadByPlay, bw1::FrameReplay::kTimers, due);
		if (read > replay->Nanoseconds() && read < following)
		{
			bw1::ReplayWorkerUntil([read] { return read; });
		}
	}
	Refill(mixer);
	Notify(mixer);
}

MMRESULT QSWaveMixGetDirectSound(HQMIXER mixer, LPVOID* direct_sound)
{
	if (mixer == NULL || direct_sound == NULL)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	// There is no DirectSound object behind this mixer. Callers must treat NULL as "none".
	*direct_sound = NULL;
	return MMSYSERR_NOERROR;
}

// --- Channels --------------------------------------------------------------------------------------

MMRESULT QSWaveMixGetChannelParams(HQMIXER mixer, DWORD channel, QMIX_CHANNEL_PARAMS* params)
{
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	WaitForRead(kReadByGetParams);
	std::lock_guard<std::mutex> guard(mixer->lock);
	Channel* ch = FindChannel(mixer, channel);
	if (ch == NULL || params == NULL)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	params->dwChannelType = ch->type;
	return MMSYSERR_NOERROR;
}

MMRESULT QSWaveMixConfigureChannel(HQMIXER mixer, DWORD channel, DWORD type, void* param1, void* param2)
{
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	if (param1 != NULL || param2 != NULL)
	{
		BW1_UNIMPLEMENTED("QSWaveMixConfigureChannel parameters");
	}
	if (((type & QMIX_CHANNELTYPE_2D) != 0) == ((type & QMIX_CHANNELTYPE_3D) != 0))
	{
		return Fail(MMSYSERR_INVALFLAG); // exactly one of 2D and 3D
	}
	std::lock_guard<std::mutex> guard(mixer->lock);
	Channel* ch = FindChannel(mixer, channel);
	if (ch == NULL)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	ch->type = type;
	return MMSYSERR_NOERROR;
}

MMRESULT QSWaveMixEnableChannel(HQMIXER mixer, DWORD channel, DWORD flags, DWORD mode)
{
	(void)flags; // every setting takes effect at once
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	if (mode & QMIX_CHANNEL_DOPPLER)
	{
		BW1_UNIMPLEMENTED("QMIX_CHANNEL_DOPPLER: Doppler pitch shift");
	}
	// QSOUND selects the QSound positioning path and NODOPPLERPITCH / PITCH_LINEAR describe pitch;
	// this mixer uses one pan and attenuation model and always has linear pitch, so they are accepted
	// without changing anything. Positional behaviour comes from the channel type's 3D bit.
	std::lock_guard<std::mutex> guard(mixer->lock);
	return FindChannel(mixer, channel) != NULL ? MMSYSERR_NOERROR : Fail(MMSYSERR_INVALPARAM);
}

MMRESULT QSWaveMixFlushChannel(HQMIXER mixer, DWORD channel, DWORD flags)
{
	(void)flags;
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	{
		std::lock_guard<std::mutex> guard(mixer->lock);
		if (FindChannel(mixer, channel) == NULL)
		{
			return Fail(MMSYSERR_INVALPARAM);
		}
		ClearQueue(mixer, channel, false);
	}
	Notify(mixer);
	return MMSYSERR_NOERROR;
}

#ifdef BW1_UNREAL_BRIDGE
// Mixes the channel's next milliseconds at once, for the device to play when it comes to them. That
// leaves the channel as it is after the wait, so the game can stop it and use it for another sound.
void bw1::bridge::FadeOut(HQMIXER mixer, unsigned long channel, unsigned long milliseconds)
{
	if (!Launched())
	{
		return Sleep(milliseconds);
	}
	if (mixer == NULL)
	{
		return;
	}
	std::lock_guard<std::mutex> guard(mixer->lock);
	Channel* ch = FindChannel(mixer, channel);
	if (!mixer->active || ch == NULL || ch->paused || ch->queue.empty())
	{
		return;
	}
	const DWORD        frames = mixer->rate * milliseconds / 1000;
	std::vector<float> sound(frames * kOutputChannels);
	MixChannel(mixer, channel, sound.data(), frames);
	if (mixer->aside.size() < sound.size())
	{
		mixer->aside.resize(sound.size());
	}
	for (size_t i = 0; i < sound.size(); ++i)
	{
		mixer->aside[i] += sound[i];
	}
}
#endif

MMRESULT QSWaveMixStopChannel(HQMIXER mixer, DWORD channel, DWORD flags)
{
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	if (flags & ~QMIX_STOP_FINISHLASTLOOP)
	{
		BW1_UNIMPLEMENTED("QSWaveMixStopChannel flags other than FINISHLASTLOOP");
	}
	{
		std::lock_guard<std::mutex> guard(mixer->lock);
		if (FindChannel(mixer, channel) == NULL)
		{
			return Fail(MMSYSERR_INVALPARAM);
		}
		if (flags & QMIX_STOP_FINISHLASTLOOP)
		{
			Channel& ch = mixer->channels[channel];
			ClearQueue(mixer, channel, true);
			if (!ch.queue.empty())
			{
				ch.queue.front().loopsLeft = 0;
				ch.queue.front().stopAtLoopEnd = true;
			}
		}
		else
		{
			ClearQueue(mixer, channel, false);
		}
	}
	Notify(mixer);
	return MMSYSERR_NOERROR;
}

MMRESULT QSWaveMixPauseChannel(HQMIXER mixer, DWORD channel, DWORD flags)
{
	(void)flags;
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	std::lock_guard<std::mutex> guard(mixer->lock);
	Channel* ch = FindChannel(mixer, channel);
	if (ch == NULL)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	ch->paused = true;
	return MMSYSERR_NOERROR;
}

MMRESULT QSWaveMixRestartChannel(HQMIXER mixer, DWORD channel, DWORD flags)
{
	(void)flags;
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	{
		std::lock_guard<std::mutex> guard(mixer->lock);
		Channel* ch = FindChannel(mixer, channel);
		if (ch == NULL)
		{
			return Fail(MMSYSERR_INVALPARAM);
		}
		ch->paused = false;
	}
	Refill(mixer);
	Notify(mixer);
	return MMSYSERR_NOERROR;
}

BOOL QSWaveMixIsChannelDone(HQMIXER mixer, DWORD channel)
{
	if (mixer == NULL)
	{
		Fail(MMSYSERR_INVALHANDLE);
		return FALSE;
	}
	std::lock_guard<std::mutex> guard(mixer->lock);
	Channel* ch = FindChannel(mixer, channel);
	if (ch == NULL)
	{
		Fail(MMSYSERR_INVALPARAM);
		return FALSE;
	}
	return ch->queue.empty() ? TRUE : FALSE;
}

MMRESULT QSWaveMixSetPanRate(HQMIXER mixer, DWORD channel, DWORD flags, DWORD rate)
{
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	std::lock_guard<std::mutex> guard(mixer->lock);
	if (flags == QMIX_ALL)
	{
		for (Channel& ch : mixer->channels)
		{
			ch.panRate = rate;
		}
		return MMSYSERR_NOERROR;
	}
	Channel* ch = FindChannel(mixer, channel);
	if (ch == NULL)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	ch->panRate = rate;
	return MMSYSERR_NOERROR;
}

MMRESULT QSWaveMixSetVolume(HQMIXER mixer, DWORD channel, DWORD flags, LONG volume)
{
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	std::lock_guard<std::mutex> guard(mixer->lock);
	Channel* ch = FindChannel(mixer, channel);
	if (ch == NULL)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	float level = (float)std::max(0L, std::min((long)kFullVolume, (long)volume));
	ch->target = level;
	if (flags & QMIX_IMMEDIATE)
	{
		ch->volume = level;
	}
	return MMSYSERR_NOERROR;
}

MMRESULT QSWaveMixSetFrequency(HQMIXER mixer, DWORD channel, DWORD flags, DWORD frequency)
{
	(void)flags;
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	std::lock_guard<std::mutex> guard(mixer->lock);
	Channel* ch = FindChannel(mixer, channel);
	if (ch == NULL || frequency == 0)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	ch->frequency = frequency;
	return MMSYSERR_NOERROR;
}

MMRESULT QSWaveMixSetDistanceMapping(HQMIXER mixer, DWORD channel, DWORD flags, QMIX_DISTANCES* distances)
{
	(void)flags;
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	std::lock_guard<std::mutex> guard(mixer->lock);
	Channel* ch = FindChannel(mixer, channel);
	if (ch == NULL || distances == NULL || distances->cbSize < sizeof(QMIX_DISTANCES))
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	ch->distances = *distances;
	ch->hasDistances = true;
	return MMSYSERR_NOERROR;
}

MMRESULT QSWaveMixSetSourcePosition(HQMIXER mixer, DWORD channel, DWORD flags, QSVECTOR* position)
{
	(void)flags;
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	std::lock_guard<std::mutex> guard(mixer->lock);
	Channel* ch = FindChannel(mixer, channel);
	if (ch == NULL || position == NULL)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	ch->world = *position;
	ch->hasWorld = true;
	ch->hasPolar = false;
	return MMSYSERR_NOERROR;
}

MMRESULT QSWaveMixSetPolarPosition(HQMIXER mixer, DWORD channel, DWORD flags, QSPOLAR* polar)
{
	(void)flags;
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	std::lock_guard<std::mutex> guard(mixer->lock);
	Channel* ch = FindChannel(mixer, channel);
	if (ch == NULL || polar == NULL)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	ch->polar = *polar;
	ch->hasPolar = true;
	ch->hasWorld = false;
	return MMSYSERR_NOERROR;
}

MMRESULT QSWaveMixGetPlayPosition(HQMIXER mixer, DWORD channel, MIXWAVE** wave, DWORD* position, DWORD flags)
{
	if (mixer == NULL || wave == NULL || position == NULL)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	if ((flags & QMIX_POSITION_MS) == (flags & QMIX_POSITION_SAMPLES))
	{
		return Fail(MMSYSERR_INVALFLAG); // exactly one unit
	}
	std::lock_guard<std::mutex> guard(mixer->lock);
	Channel* ch = FindChannel(mixer, channel);
	if (ch == NULL)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	if (ch->queue.empty())
	{
		*wave = NULL;
		*position = 0;
		return MMSYSERR_NOERROR;
	}
	const Entry& e = ch->queue.front();
	DWORD frames = (DWORD)e.pos;
	*wave = e.wave;
	if (flags & QMIX_POSITION_MS)
	{
		const DWORD rate = e.wave->pcm.wf.nSamplesPerSec;
		*position = (DWORD)(((uint64_t)frames * 1000 + rate / 2) / rate); // to the nearest one
	}
	else
	{
		*position = frames;
	}
	return MMSYSERR_NOERROR;
}

// --- Listener --------------------------------------------------------------------------------------

MMRESULT QSWaveMixSetListenerPosition(HQMIXER mixer, QSVECTOR* position, DWORD flags)
{
	(void)flags;
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	if (position == NULL)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	std::lock_guard<std::mutex> guard(mixer->lock);
	mixer->listener.position = *position;
	return MMSYSERR_NOERROR;
}

MMRESULT QSWaveMixSetListenerOrientation(HQMIXER mixer, QSVECTOR* front, QSVECTOR* up, DWORD flags)
{
	(void)flags;
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	if (front == NULL || up == NULL)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	Vec3 f = ToVec(*front);
	Vec3 u = ToVec(*up);
	if (Dot(f, f) == 0.0 || Dot(u, u) == 0.0)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	std::lock_guard<std::mutex> guard(mixer->lock);
	mixer->listener.front = *front;
	mixer->listener.up = *up;
	return MMSYSERR_NOERROR;
}

MMRESULT QSWaveMixSetListenerVelocity(HQMIXER mixer, QSVECTOR* velocity, DWORD flags)
{
	(void)flags;
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	// Velocity only drives Doppler, which is not implemented (its option and channel flags are
	// rejected), so the value is validated and otherwise unused.
	return velocity != NULL ? MMSYSERR_NOERROR : Fail(MMSYSERR_INVALPARAM);
}

MMRESULT QSWaveMixSetListenerRolloff(HQMIXER mixer, float rolloff, DWORD flags)
{
	(void)flags;
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	if (rolloff < 0.0f)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}
	std::lock_guard<std::mutex> guard(mixer->lock);
	mixer->listener.rolloff = rolloff;
	return MMSYSERR_NOERROR;
}

// --- Waves -----------------------------------------------------------------------------------------

MIXWAVE* QSWaveMixOpenWaveEx(HQMIXER mixer, QMIXWAVEPARAMS* params, DWORD flags)
{
	if (mixer == NULL || params == NULL)
	{
		Fail(MMSYSERR_INVALHANDLE);
		return NULL;
	}

	SourceWave src;
	std::vector<uint8_t> file;
	switch (flags)
	{
	case QMIX_FILE:
	case QMIX_FILESTREAM: // the whole file is read: playback is the same, only memory use differs
		if (params->FileName == NULL || !ReadWholeFile(params->FileName, file) ||
		    !ParseRiff(file.data(), file.size(), &src))
		{
			Fail(MMSYSERR_INVALPARAM);
			return NULL;
		}
		break;
	case QMIX_MEMORY:
	{
		// FileName points at an MMIOINFO over an in-memory RIFF image (fccIOProc == FOURCC_MEM).
		const MMIOINFO* info = reinterpret_cast<const MMIOINFO*>(params->FileName);
		if (info == NULL || info->fccIOProc != FOURCC_MEM)
		{
			BW1_UNIMPLEMENTED("QMIX_MEMORY from an mmio file handle rather than FOURCC_MEM");
		}
		if (!ParseRiff(reinterpret_cast<const uint8_t*>(info->pchBuffer), (size_t)info->cchBuffer, &src))
		{
			Fail(MMSYSERR_INVALPARAM);
			return NULL;
		}
		break;
	}
	case QMIX_RESIDENT:
	{
		if (params->Resident.Format == NULL || params->Resident.Data == NULL)
		{
			Fail(MMSYSERR_INVALPARAM);
			return NULL;
		}
		src.format = *params->Resident.Format;
		const uint8_t* after = reinterpret_cast<const uint8_t*>(params->Resident.Format + 1);
		src.extension.assign(after, after + src.format.cbSize);
		src.data = reinterpret_cast<const uint8_t*>(params->Resident.Data);
		src.bytes = params->Resident.Bytes;
		src.factSamples = 0;
		break;
	}
	default:
		BW1_UNIMPLEMENTED("QSWaveMixOpenWaveEx mode other than FILE, FILESTREAM, MEMORY or RESIDENT");
	}

	MIXWAVE* wave = MakeWave(src);
	if (wave == NULL)
	{
		Fail(MMSYSERR_INVALPARAM);
	}
	return wave;
}

MMRESULT QSWaveMixFreeWave(HQMIXER mixer, MIXWAVE* wave)
{
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	if (wave == NULL)
	{
		return MMSYSERR_NOERROR;
	}
	{
		std::lock_guard<std::mutex> guard(mixer->lock);
		// A wave still playing stops here. Its stop notification, if one is due, goes out with a NULL
		// wave so that callbacks never receive the freed pointer.
		for (DWORD index = 0; index < mixer->channels.size(); ++index)
		{
			std::deque<Entry>& queue = mixer->channels[index].queue;
			for (size_t i = 0; i < queue.size();)
			{
				if (queue[i].wave == wave)
				{
					QueueStop(mixer, index, queue[i], NULL);
					queue.erase(queue.begin() + i);
				}
				else
				{
					++i;
				}
			}
		}
		for (Notification& n : mixer->pending)
		{
			if (n.wave == wave)
			{
				n.wave = NULL;
			}
		}
	}
	Notify(mixer);
	delete wave->data;
	delete wave;
	return MMSYSERR_NOERROR;
}

MMRESULT QSWaveMixPlayEx(HQMIXER mixer, DWORD channel, DWORD flags, MIXWAVE* wave, DWORD loop_count,
                         QMIXPLAYPARAMS* play_params)
{
	if (mixer == NULL)
	{
		return Fail(MMSYSERR_INVALHANDLE);
	}
	if (flags & ~(QMIX_IMMEDIATE | QMIX_CLEARQUEUE | QMIX_PLAY_NOTIFYSTOP))
	{
		BW1_UNIMPLEMENTED("QSWaveMixPlayEx flags other than IMMEDIATE, CLEARQUEUE and PLAY_NOTIFYSTOP");
	}
	if (wave == NULL || wave->data == NULL)
	{
		return Fail(MMSYSERR_INVALPARAM);
	}

	WaitForRead(kReadByPlay);
	Entry entry;
	entry.wave = wave;
	entry.pos = 0;
	entry.loopsLeft = (int32_t)loop_count < 0 ? -1 : (long)loop_count;
	entry.loopStart = 0;
	entry.loopEnd = 0;
	entry.stopAtLoopEnd = false;
	entry.callback = NULL;
	entry.user = 0;
	entry.notifyStop = (flags & QMIX_PLAY_NOTIFYSTOP) != 0;
	if (play_params != NULL)
	{
		DWORD frames = wave->data->frames;
		if (play_params->lStart > 0)
		{
			entry.pos = std::min((DWORD)play_params->lStart, frames);
		}
		if (play_params->lEndLoop > play_params->lStartLoop && play_params->lStartLoop >= 0)
		{
			entry.loopStart = std::min((DWORD)play_params->lStartLoop, frames);
			entry.loopEnd = std::min((DWORD)play_params->lEndLoop, frames);
		}
		entry.callback = play_params->callback;
		entry.user = (unsigned long)play_params->dwUser;
	}

	{
		std::lock_guard<std::mutex> guard(mixer->lock);
		Channel* ch = FindChannel(mixer, channel);
		if (ch == NULL)
		{
			return Fail(MMSYSERR_INVALPARAM);
		}
		if (flags & QMIX_CLEARQUEUE)
		{
			ClearQueue(mixer, channel, true);
		}
		if (flags & QMIX_IMMEDIATE)
		{
			StopFront(mixer, channel);
			ch->queue.push_front(entry);
		}
		else
		{
			ch->queue.push_back(entry);
		}
	}
	// A replaced sound's callback precedes the caller's own bookkeeping for the new one.
	Notify(mixer);
	Refill(mixer);
	Notify(mixer);
	return MMSYSERR_NOERROR;
}
