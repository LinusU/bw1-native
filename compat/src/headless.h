// Headless mode: no window is ever shown, and rendering goes to an offscreen texture. Selected with the
// --headless command line flag or BW1_HEADLESS=1.
#pragma once

#include <cstdlib>
#include <cstring>

namespace bw1
{
inline bool Headless()
{
	static const bool headless = [] {
		const char* value = getenv("BW1_HEADLESS");
		return value && *value && strcmp(value, "0") != 0;
	}();
	return headless;
}

// Opt-in desktop fullscreen (never exclusive), selected with BW1_FULLSCREEN=1.
inline bool WantFullscreen()
{
	const char* value = getenv("BW1_FULLSCREEN");
	return value && *value && strcmp(value, "0") != 0;
}
} // namespace bw1
