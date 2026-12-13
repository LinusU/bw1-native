// Shared state of the user32 / DirectInput layers. Not visible to decomp code.
//
// The game is single-UI-threaded: one top-level window, one message queue, every SDL call on the main
// thread. Other threads (the game's mouse thread, the log dialog thread) only post messages and read
// the input state cached here by the pump, so they never call SDL.
#pragma once

#include <windows.h>

#include <SDL3/SDL.h>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "immortal.h"
#include "platform.h"

namespace bw1::user32
{
struct WindowClass
{
	std::string name;
	ATOM atom;
	UINT style;
	WNDPROC proc;
	HICON icon;
	HCURSOR cursor;
};

// A window. Only the first top-level window is backed by an SDL window; dialogs and their controls
// are virtual objects that exist so the dialog procedures run (see DialogBoxParamA).
struct Window
{
	const WindowClass* cls = nullptr;
	WNDPROC proc = nullptr;
	DLGPROC dialogProc = nullptr;
	DWORD style = 0;
	DWORD exStyle = 0;
	std::string text;
	// Client size. The client origin is the origin of the virtual screen (see ClientToScreen).
	int x = 0, y = 0, width = 0, height = 0;
	HWND parent = nullptr;
	int id = 0;
	bool visible = false;
	bool enabled = true;
	bool needsPaint = false;
	bool trackLeave = false;
	bool dialogEnded = false;
	INT_PTR dialogResult = 0;
	int checkState = 0;
	std::vector<std::string> listItems;
	std::map<int, HWND> controls;
	LONG_PTR userData = 0;
	HINSTANCE instance = nullptr;
	std::thread::id owner;
	SDL_Window* sdl = nullptr;
};

// --- windows ------------------------------------------------------------------------------------------------
// Looks a handle up; nullptr for NULL and for handles that were never created or were destroyed.
Window* Find(HWND hwnd);
inline HWND ToHandle(Window* window) { return reinterpret_cast<HWND>(window); }
Window* MainWindow();
// Initialises SDL's video and event subsystems on first use and records the calling thread as the UI thread.
void EnsureSDL();
bool IsUIThread();
// Keeps the SDL window at the aspect ratio of the client area while the user drags its edges, or lifts the
// constraint (fullscreen letterboxes instead).
void UpdateAspectRatio(Window* window, bool constrain);
// Registers / forgets a Window object (the dialog code makes virtual ones).
Window* AddVirtualWindow(std::unique_ptr<Window> window);
void RemoveWindow(HWND hwnd);
HBITMAP LoadBitmapFile(const char* path); // gdi32.cpp
LRESULT SendTo(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
// The virtual display mode ChangeDisplaySettingsA records and GetSystemMetrics reports.
void GetVirtualDisplayMode(int* width, int* height, int* bitsPerPixel);

// --- messages -----------------------------------------------------------------------------------------------
void Post(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
// Drops what is queued for a window that is going away.
void PurgeMessages(HWND hwnd);
// Waits for SDL events for up to waitMs and queues what they translate to. UI thread only.
void Pump(int waitMs);
// Called from the pump when SDL reports the window focus changing.
void SetAppActive(bool active);
bool AppActive();

// --- cached input state, written by the pump ----------------------------------------------------------------
struct InputState
{
	std::atomic<int> mouseX{0};
	std::atomic<int> mouseY{0};
	std::atomic<bool> vkDown[256];
	// Relative motion and wheel movement since DirectInput last looked (a mouse is raw input in DirectInput).
	std::atomic<int> deltaX{0};
	std::atomic<int> deltaY{0};
	std::atomic<int> deltaWheel{0};
	InputState()
	{
		for (auto& down : vkDown)
			down = false;
	}
};
InputState& Input();

// --- keyboard tables (user32_keys.cpp) ----------------------------------------------------------------------
struct KeyInfo
{
	SDL_Scancode scancode;
	uint8_t set1; // PS/2 set 1 make code, which is what WM_KEY* lParam carries
	bool extended;
	uint8_t vk;
	const char* name;
};
const KeyInfo* KeyFromScancode(SDL_Scancode scancode);
const KeyInfo* KeyFromSet1(uint8_t set1, bool extended);
const KeyInfo* KeyFromVK(int vk);
} // namespace bw1::user32
