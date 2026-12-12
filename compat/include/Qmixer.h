/* QSound QMixer (QSWaveMix) API, as used by the LHAudio sources. Only the names the decomp uses
 * are declared. Flag values are local to this port. The implementation is qmixer.cpp, a software
 * mixer on SDL audio. */
#ifndef BW1_COMPAT_QMIXER_H
#define BW1_COMPAT_QMIXER_H

#include <stdint.h>

#include "windows.h"
#include "mmreg.h"
#include "mmsystem.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct HQMIXER__* HQMIXER;

/* A loaded wave. The decomp reads its PCM format (wave->pcm.wf) for the sample's frequency. The
 * sample data behind `data` belongs to qmixer.cpp. */
struct QMixWaveData;
typedef struct MIXWAVE
{
	union
	{
		struct
		{
			WAVEFORMATEX wf;
			WORD         wBitsPerSample;
		} pcm;
	};
	struct QMixWaveData* data;
} MIXWAVE;

typedef struct QSVECTOR
{
	float x;
	float y;
	float z;
} QSVECTOR;

typedef struct QSPOLAR
{
	float azimuth;
	float elevation;
	float range;
} QSPOLAR;

typedef struct QMIX_DISTANCES
{
	DWORD cbSize;
	float minDistance;
	float maxDistance;
	float scale;
} QMIX_DISTANCES;

typedef struct QMIX_CHANNEL_PARAMS
{
	DWORD dwSize;
	DWORD dwChannelType;
} QMIX_CHANNEL_PARAMS;

typedef struct QMIX_RESIDENT_WAVE
{
	WAVEFORMATEX* Format;
	char*         Data;
	DWORD         Bytes;
	DWORD         Samples;
	DWORD         Tag;
} QMIX_RESIDENT_WAVE;

typedef struct QMIXWAVEPARAMS
{
	DWORD              dwSize;
	LPCSTR             FileName;
	QMIX_RESIDENT_WAVE Resident;
} QMIXWAVEPARAMS;

typedef void(CALLBACK* QMIX_PLAY_CALLBACK)(int channel, struct MIXWAVE* wave, unsigned long user);

typedef struct QMIXPLAYPARAMS
{
	DWORD            dwSize;
	LONG             lStart;
	LONG             lStartLoop;
	LONG             lEndLoop;
	QMIX_PLAY_CALLBACK callback;
	DWORD_PTR        dwUser;
} QMIXPLAYPARAMS;

typedef struct QMIXCONFIG
{
	DWORD  dwSize;
	DWORD  dwFlags;
	DWORD  dwSamplingRate;
	int    iChannels;
	int    iChannels3dQS;
	int    iLatency;
	int    iMath;
	int    iOutput;
	void*  lpIDirectSound;
	const GUID* lpGuid;
	HWND   hwnd;
} QMIXCONFIG;

/* Config flags (QMIXCONFIG::dwFlags) and output selection (QMIXCONFIG::iOutput). */
#define QMIX_CONFIG_LEFTCOORDS       0x00000001u
#define QMIX_CONFIG_USEPRIMARY       0x00000002u
#define QMIX_CONFIG_PLAYSILENCE      0x00000004u
#define QMIX_CONFIG_GLOBALROLLOFF    0x00000008u
#define QMIX_CONFIG_OUTPUT_DETECT    0x00000001
#define QMIX_CONFIG_OUTPUT_DIRECTSOUND 0x00000002
#define QMIX_CONFIG_OUTPUT_WAVEOUT   0x00000003

/* Session options (QSWaveMixSetOptions). */
#define QMIX_OPTIONS_CROSSOVER       0x00000001u
#define QMIX_OPTIONS_REAR            0x00000002u
#define QMIX_OPTIONS_FLIPOUTPUT      0x00000004u
#define QMIX_OPTIONS_DOPPLER         0x00000008u

/* Speaker placement (QSWaveMixSetSpeakerPlacement). */
#define QMIX_SPEAKERS_MONO           1u
#define QMIX_SPEAKERS_STEREO         2u
#define QMIX_SPEAKERS_QUAD           4u

/* Wave open modes (QSWaveMixOpenWaveEx). */
#define QMIX_FILE                    0x00000001u
#define QMIX_FILESTREAM              0x00000002u
#define QMIX_RESIDENT                0x00000004u
#define QMIX_MEMORY                  0x00000008u

/* Channel types (QMIX_CHANNEL_PARAMS::dwChannelType and QSWaveMixConfigureChannel). */
#define QMIX_CHANNELTYPE_2D          0x00000001u
#define QMIX_CHANNELTYPE_3D          0x00000002u
#define QMIX_CHANNELTYPE_QSOUND      0x00000004u
#define QMIX_CHANNELTYPE_STREAMING   0x00000008u

/* Channel enable modes (QSWaveMixEnableChannel). */
#define QMIX_CHANNEL_QSOUND          0x00000001u
#define QMIX_CHANNEL_DOPPLER         0x00000002u
#define QMIX_CHANNEL_NODOPPLERPITCH  0x00000004u
#define QMIX_CHANNEL_PITCH_LINEAR    0x00000008u

/* Generic call flags. */
#define QMIX_ALL                     0xFFFFFFFFu
#define QMIX_OPENALL                 0x00000001u
#define QMIX_IMMEDIATE               0x00000100u
#define QMIX_CLEARQUEUE              0x00000200u
#define QMIX_PLAY_NOTIFYSTOP         0x00000400u
#define QMIX_STOP_FINISHLASTLOOP     0x00000800u
#define QMIX_POSITION_MS             0x00001000u
#define QMIX_POSITION_SAMPLES        0x00002000u

MMRESULT QSWaveMixGetLastError(void);
MMRESULT QSWaveMixGetErrorText(MMRESULT error, char* text, UINT text_size);

HQMIXER QSWaveMixInitEx(QMIXCONFIG* config);
MMRESULT QSWaveMixActivate(HQMIXER mixer, BOOL active);
MMRESULT QSWaveMixSetOptions(HQMIXER mixer, DWORD options, LPVOID reserved);
MMRESULT QSWaveMixOpenChannel(HQMIXER mixer, DWORD channel, DWORD flags);
MMRESULT QSWaveMixSetSpeakerPlacement(HQMIXER mixer, DWORD placement);
void QSWaveMixCloseSession(HQMIXER mixer);
void QSWaveMixPump(void);
MMRESULT QSWaveMixGetDirectSound(HQMIXER mixer, LPVOID* direct_sound);

MMRESULT QSWaveMixGetChannelParams(HQMIXER mixer, DWORD channel, QMIX_CHANNEL_PARAMS* params);
MMRESULT QSWaveMixConfigureChannel(HQMIXER mixer, DWORD channel, DWORD type, void* param1, void* param2);
MMRESULT QSWaveMixEnableChannel(HQMIXER mixer, DWORD channel, DWORD flags, DWORD mode);
MMRESULT QSWaveMixFlushChannel(HQMIXER mixer, DWORD channel, DWORD flags);
MMRESULT QSWaveMixStopChannel(HQMIXER mixer, DWORD channel, DWORD flags);
MMRESULT QSWaveMixPauseChannel(HQMIXER mixer, DWORD channel, DWORD flags);
MMRESULT QSWaveMixRestartChannel(HQMIXER mixer, DWORD channel, DWORD flags);
BOOL QSWaveMixIsChannelDone(HQMIXER mixer, DWORD channel);
MMRESULT QSWaveMixSetPanRate(HQMIXER mixer, DWORD channel, DWORD flags, DWORD rate);
MMRESULT QSWaveMixSetVolume(HQMIXER mixer, DWORD channel, DWORD flags, LONG volume);
MMRESULT QSWaveMixSetFrequency(HQMIXER mixer, DWORD channel, DWORD flags, DWORD frequency);
MMRESULT QSWaveMixSetDistanceMapping(HQMIXER mixer, DWORD channel, DWORD flags, QMIX_DISTANCES* distances);
MMRESULT QSWaveMixSetSourcePosition(HQMIXER mixer, DWORD channel, DWORD flags, QSVECTOR* position);
MMRESULT QSWaveMixSetPolarPosition(HQMIXER mixer, DWORD channel, DWORD flags, QSPOLAR* polar);
MMRESULT QSWaveMixGetPlayPosition(HQMIXER mixer, DWORD channel, struct MIXWAVE** wave, DWORD* position, DWORD flags);

MMRESULT QSWaveMixSetListenerPosition(HQMIXER mixer, QSVECTOR* position, DWORD flags);
MMRESULT QSWaveMixSetListenerOrientation(HQMIXER mixer, QSVECTOR* front, QSVECTOR* up, DWORD flags);
MMRESULT QSWaveMixSetListenerVelocity(HQMIXER mixer, QSVECTOR* velocity, DWORD flags);
MMRESULT QSWaveMixSetListenerRolloff(HQMIXER mixer, float rolloff, DWORD flags);

struct MIXWAVE* QSWaveMixOpenWaveEx(HQMIXER mixer, QMIXWAVEPARAMS* params, DWORD flags);
MMRESULT QSWaveMixFreeWave(HQMIXER mixer, struct MIXWAVE* wave);
MMRESULT QSWaveMixPlayEx(HQMIXER mixer, DWORD channel, DWORD flags, struct MIXWAVE* wave, DWORD loop_count,
                         QMIXPLAYPARAMS* play_params);

#ifdef __cplusplus
}

/* The decomp passes unsigned long (64-bit on this target) where the API takes DWORD*. */
inline MMRESULT QSWaveMixGetPlayPosition(HQMIXER mixer, DWORD channel, struct MIXWAVE** wave,
                                         unsigned long* position, DWORD flags)
{
	DWORD value = 0;
	MMRESULT result = QSWaveMixGetPlayPosition(mixer, channel, wave, &value, flags);
	*position = value;
	return result;
}
#endif

#endif /* BW1_COMPAT_QMIXER_H */
