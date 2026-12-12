// Internal interfaces shared between the compat subsystems. Not visible to decomp code.
#pragma once

#include <cstddef>
#include <string>

struct SDL_Window;

namespace bw1
{
// --- kernel32 (compat/src/kernel32_*.cpp) ---------------------------------------------------------
// Translates a game path ("Data\\Landscape\\Land1.lnd", "C:\\...", "./x") to a host path: backslashes
// become slashes, a drive prefix is dropped, and each component that does not exist as spelled is
// matched case-insensitively against its directory. Returns the translated path even when the file
// does not exist (for creating files).
std::string TranslatePath(const char* path);

// Plugin DLLs that the game would LoadLibrary but that are replaced by native code (the originals
// are x86 binaries). LoadLibraryA on a file name (any directory, with or without ".dll", case
// insensitive) listed in kBuiltinModules returns a fake HMODULE, and GetProcAddress on it looks the
// name up in the module's export table. To replace another plugin, add a module to the table in
// kernel32_misc.cpp.
struct BuiltinExport
{
	const char* name;
	void* address;
};
struct BuiltinModule
{
	const char* name; // file name without directory or extension, e.g. "ScriptLibraryR"
	const BuiltinExport* exports;
	size_t export_count;
};

// --- user32 (compat/src/user32_*.cpp) -------------------------------------------------------------
// The SDL window backing the game's main HWND, or nullptr before CreateWindowExA ran.
SDL_Window* MainSDLWindow();
// Drains SDL events into the Win32 message queue; called by PeekMessage/GetMessage and DirectInput.
void PumpSDLEvents();

namespace user32
{
// Records the display mode DirectDraw's SetDisplayMode asked for, as ChangeDisplaySettings does: the display
// is never really switched, but GetSystemMetrics(SM_CXSCREEN) and friends report it.
void SetVirtualDisplayMode(int width, int height, int bitsPerPixel);
} // namespace user32
} // namespace bw1
