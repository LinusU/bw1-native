// Bink video: not implemented yet. Opening a movie fails, which the game treats as "no movie".
#include <bink/bink.h>

#include <SDL3/SDL_log.h>

extern "C" HBINK BinkOpen(const char* name, uint32_t)
{
	SDL_Log("bink: skipping movie %s (video playback not implemented)", name ? name : "(null)");
	return nullptr;
}

extern "C" void BinkClose(HBINK) {}
extern "C" int32_t BinkDoFrame(HBINK) { return 0; }
extern "C" void BinkNextFrame(HBINK) {}
extern "C" int32_t BinkWait(HBINK) { return 0; }
extern "C" int32_t BinkCopyToBuffer(HBINK, void*, int32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return 0; }
extern "C" void BinkGoto(HBINK, uint32_t, int32_t) {}
extern "C" void BinkGetSummary(HBINK, BINKSUMMARY* summary) { *summary = {}; }
extern "C" void BinkService(HBINK) {}
extern "C" int32_t BinkSetSoundOnOff(HBINK, int32_t) { return 0; }
extern "C" int32_t BinkSoundUseDirectSound(void*) { return 1; }
extern "C" void BinkGetRealtime(HBINK, BINKREALTIME*, uint32_t) {}
