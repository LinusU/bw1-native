// Only forced into game units. Keep the platform layer, SDL and tools on
// their normal wall clock even when a replay supplies the game's calendar.
#pragma once

#include <ctime>

extern "C" time_t bw1_time(time_t* destination);
#define time(destination) bw1_time(destination)
