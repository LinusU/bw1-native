/* Native replacement for the Bink SDK header: only what LHVideoPlayer uses.
 * Video playback is not implemented yet: BinkOpen returns no handle, so the game skips movies. */
#ifndef BW1_COMPAT_BINK_H
#define BW1_COMPAT_BINK_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BINK* HBINK;

typedef struct BINKSUMMARY
{
	uint32_t Width;
	uint32_t Height;
	uint32_t TotalTime;
	uint32_t FileFrameRate;
	uint32_t FileFrameRateDiv;
	uint32_t FrameRate;
	uint32_t FrameRateDiv;
	uint32_t TotalOpenTime;
	uint32_t TotalFrames;
	uint32_t TotalPlayedFrames;
} BINKSUMMARY, *HBINKSUMMARY;

#define BINKNOTHREADEDIO 0x08000000u
#define BINKNOSKIP 0x00080000u
#define BINKSURFACE565 10
#define BINKSURFACE555 9
#define BINKSURFACE4444 8

HBINK BinkOpen(const char* name, uint32_t flags);
void BinkClose(HBINK bink);
int32_t BinkDoFrame(HBINK bink);
void BinkNextFrame(HBINK bink);
int32_t BinkWait(HBINK bink);
int32_t BinkCopyToBuffer(HBINK bink, void* dest, int32_t dest_pitch, uint32_t dest_height, uint32_t x, uint32_t y,
                         uint32_t flags);
void BinkGoto(HBINK bink, uint32_t frame, int32_t flags);
void BinkGetSummary(HBINK bink, BINKSUMMARY* summary);
void BinkService(HBINK bink);
int32_t BinkSetSoundOnOff(HBINK bink, int32_t on);
int32_t BinkSoundUseDirectSound(void* direct_sound);
typedef struct BINKREALTIME
{
	uint32_t FrameNum;
	uint32_t FramesTime;
	uint32_t ReadBufferSize;
	uint32_t FramesVideoDecompTime;
	uint32_t FramesAudioDecompTime;
	uint32_t FramesReadTime;
	uint32_t FramesThreadReadTime;
	uint32_t FramesIdleReadTime;
	uint32_t FramesBlitTime;
	uint32_t ReadBufferUsed;
	uint32_t FramesDataRate;
} BINKREALTIME;

void BinkGetRealtime(HBINK bink, BINKREALTIME* realtime, uint32_t frames);

#ifdef __cplusplus
}
#endif

#endif /* BW1_COMPAT_BINK_H */
