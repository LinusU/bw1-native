// What shows whether a frame replay still follows the original: one random number too many or too few
// changes these in every later frame. For BW1_STATE_LOG (compat/src/frame_replay.h).
#include <stdint.h>
#include <string>
#include <string.h>

#define LHLogLibraryName "replay"

#include <Black/Game.h>

extern "C" void bw1_replay_state(uint32_t (&state)[3])
{
	if (GGame::g_game != NULL)
	{
		state[0] = GGame::g_game->data.RandSeed;
		state[1] = GGame::g_game->data.LocalRandSeed;
		state[2] = GGame::g_game->data.GameTurn;
	}
}
