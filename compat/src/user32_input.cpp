// SDL events -> Win32 messages and input state: keyboard, mouse, cursor, capture.
//
// Everything that touches SDL runs on the UI thread. The game's mouse thread polls GetAsyncKeyState and
// GetCursorPos, so those answer from the state the pump caches in Input().
#include "headless.h"
#include "frame_replay.h"
#ifdef BW1_UNREAL_BRIDGE
#include "bridge.h"
#endif
#include "user32_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include "gpu.h"

namespace bw1::user32
{
namespace
{
std::atomic<bool> g_appActive{true};
HWND g_capture = nullptr;
int g_showCount = 0;
HCURSOR g_cursor = nullptr;
bool g_cursorSet = false;
float g_wheelRemainder = 0;
// When the window lost focus (SDL_GetTicks, never 0) and the loss has not been passed on yet; 0 if none.
Uint64 g_focusLostAt = 0;
// SetCursorPos asks SDL to warp the pointer, which SDL reports as a motion event; DirectInput's raw
// deltas must not see it.
struct Warp
{
	bool pending = false;
	float x = 0, y = 0; // window coordinates (points)
} g_warp;
// Sub-pixel remainder of the relative motion, in game pixels.
float g_deltaRemainderX = 0, g_deltaRemainderY = 0;
// A warp requested off the UI thread, carried out by the next pump.
std::atomic<bool> g_deferredWarp{false};
std::atomic<int> g_deferredWarpX{0}, g_deferredWarpY{0};

int ModifierFlags()
{
	InputState& in = Input();
	int flags = 0;
	if (in.vkDown[VK_SHIFT])
		flags |= MK_SHIFT;
	if (in.vkDown[VK_CONTROL])
		flags |= MK_CONTROL;
	return flags;
}

int ButtonFlags()
{
	InputState& in = Input();
	int flags = 0;
	if (in.vkDown[VK_LBUTTON])
		flags |= MK_LBUTTON;
	if (in.vkDown[VK_RBUTTON])
		flags |= MK_RBUTTON;
	if (in.vkDown[VK_MBUTTON])
		flags |= MK_MBUTTON;
	if (in.vkDown[VK_XBUTTON1])
		flags |= MK_XBUTTON1;
	if (in.vkDown[VK_XBUTTON2])
		flags |= MK_XBUTTON2;
	return flags | ModifierFlags();
}

LPARAM PointParam(int x, int y) { return MAKELPARAM((WORD)(short)x, (WORD)(short)y); }

void SetVK(int vk, bool down) { Input().vkDown[vk & 0xFF] = down; }

// Keeps the generic Shift/Ctrl/Alt virtual keys in step with their left/right halves.
void UpdateModifierVK(int vk, bool down)
{
	InputState& in = Input();
	SetVK(vk, down);
	if (vk == VK_LSHIFT || vk == VK_RSHIFT)
		SetVK(VK_SHIFT, in.vkDown[VK_LSHIFT] || in.vkDown[VK_RSHIFT]);
	else if (vk == VK_LCONTROL || vk == VK_RCONTROL)
		SetVK(VK_CONTROL, in.vkDown[VK_LCONTROL] || in.vkDown[VK_RCONTROL]);
	else if (vk == VK_LMENU || vk == VK_RMENU)
		SetVK(VK_MENU, in.vkDown[VK_LMENU] || in.vkDown[VK_RMENU]);
}

int GenericVK(int vk)
{
	switch (vk)
	{
	case VK_LSHIFT:
	case VK_RSHIFT:
		return VK_SHIFT;
	case VK_LCONTROL:
	case VK_RCONTROL:
		return VK_CONTROL;
	case VK_LMENU:
	case VK_RMENU:
		return VK_MENU;
	}
	return vk;
}

void ReleaseAllInput()
{
	InputState& in = Input();
	for (auto& down : in.vkDown)
		down = false;
}

// Code points in 0x80-0x9F of the Windows ANSI code page that are not at their Unicode value.
int AnsiFromUnicode(uint32_t cp)
{
	if (cp < 0x80 || (cp >= 0xA0 && cp <= 0xFF))
		return (int)cp;
	static const struct
	{
		uint32_t unicode;
		uint8_t ansi;
	} kExtra[] = {{0x20AC, 0x80}, {0x201A, 0x82}, {0x0192, 0x83}, {0x201E, 0x84}, {0x2026, 0x85}, {0x2020, 0x86},
	              {0x2021, 0x87}, {0x02C6, 0x88}, {0x2030, 0x89}, {0x0160, 0x8A}, {0x2039, 0x8B}, {0x0152, 0x8C},
	              {0x017D, 0x8E}, {0x2018, 0x91}, {0x2019, 0x92}, {0x201C, 0x93}, {0x201D, 0x94}, {0x2022, 0x95},
	              {0x2013, 0x96}, {0x2014, 0x97}, {0x02DC, 0x98}, {0x2122, 0x99}, {0x0161, 0x9A}, {0x203A, 0x9B},
	              {0x0153, 0x9C}, {0x017E, 0x9E}, {0x0178, 0x9F}};
	for (const auto& entry : kExtra)
		if (entry.unicode == cp)
			return entry.ansi;
	return -1;
}

void PostText(Window* window, const char* utf8)
{
	HWND hwnd = ToHandle(window);
	while (*utf8)
	{
		size_t length = SDL_strlen(utf8);
		const char* cursor = utf8;
		uint32_t cp = SDL_StepUTF8(&cursor, &length);
		utf8 = cursor;
		if (cp == 0)
			break;
		int ansi = AnsiFromUnicode(cp);
		if (ansi >= 0)
			Post(hwnd, WM_CHAR, (WPARAM)ansi, 1);
		else if (cp < 0x10000)
			Post(hwnd, WM_USER + 0x10, (WPARAM)cp, 0); // the game's path for characters its ANSI one cannot carry
	}
}

void HandleKey(Window* window, const SDL_KeyboardEvent& key)
{
	const KeyInfo* info = KeyFromScancode(key.scancode);
	if (!info)
		return;
	bool down = key.down;
	if (info->vk == VK_LSHIFT || info->vk == VK_RSHIFT || info->vk == VK_LCONTROL || info->vk == VK_RCONTROL ||
	    info->vk == VK_LMENU || info->vk == VK_RMENU)
		UpdateModifierVK(info->vk, down);
	else
		SetVK(info->vk, down);

	bool alt = (key.mod & SDL_KMOD_ALT) != 0 || info->vk == VK_LMENU || info->vk == VK_RMENU;
	bool sys = (alt && !(key.mod & SDL_KMOD_CTRL)) || info->vk == VK_F10;
	LPARAM lParam = 1 | ((LPARAM)info->set1 << 16) | ((LPARAM)info->extended << 24) | ((LPARAM)(alt ? 1 : 0) << 29);
	if (!down)
		lParam |= (LPARAM)1 << 30 | (LPARAM)1 << 31;
	else if (key.repeat)
		lParam |= (LPARAM)1 << 30;
	lParam = (LPARAM)(int32_t)(uint32_t)lParam;
	UINT message = down ? (sys ? WM_SYSKEYDOWN : WM_KEYDOWN) : (sys ? WM_SYSKEYUP : WM_KEYUP);
	Post(ToHandle(window), message, (WPARAM)GenericVK(info->vk), lParam);

	// SDL's text input does not report these; Windows turns them into characters.
	if (down && !(key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT)))
	{
		switch (info->vk)
		{
		case VK_RETURN:
			Post(ToHandle(window), WM_CHAR, '\r', lParam);
			break;
		case VK_BACK:
			Post(ToHandle(window), WM_CHAR, '\b', lParam);
			break;
		case VK_TAB:
			Post(ToHandle(window), WM_CHAR, '\t', lParam);
			break;
		case VK_ESCAPE:
			Post(ToHandle(window), WM_CHAR, 0x1B, lParam);
			break;
		}
	}
}

// Windows never lets the pointer leave the screen.
void MovePointer(const Window* window, int x, int y)
{
	Input().mouseX = std::clamp(x, 0, std::max(window->width - 1, 0));
	Input().mouseY = std::clamp(y, 0, std::max(window->height - 1, 0));
}

// Window coordinates (points) to game coordinates, through the letterbox the present uses, clamped to the
// client area. Before the first present the window is taken to show the client area edge to edge.
void ClientFromWindow(Window* window, float wx, float wy, int* x, int* y)
{
	float gx = wx, gy = wy;
	if (!gpu::WindowToGame(wx, wy, &gx, &gy))
	{
		int ww = 0, wh = 0;
		SDL_GetWindowSize(window->sdl, &ww, &wh);
		if (ww > 0 && wh > 0)
		{
			gx = wx * window->width / ww;
			gy = wy * window->height / wh;
		}
	}
	*x = std::clamp((int)std::floor(gx), 0, std::max(window->width - 1, 0));
	*y = std::clamp((int)std::floor(gy), 0, std::max(window->height - 1, 0));
}

// Game coordinates to window coordinates (points); the inverse of ClientFromWindow.
void WindowFromClient(Window* window, float gx, float gy, float* wx, float* wy)
{
	if (gpu::GameToWindow(gx, gy, wx, wy))
		return;
	int ww = 0, wh = 0;
	SDL_GetWindowSize(window->sdl, &ww, &wh);
	*wx = window->width > 0 ? gx * ww / window->width : gx;
	*wy = window->height > 0 ? gy * wh / window->height : gy;
}

void HandleMotion(Window* window, const SDL_MouseMotionEvent& motion)
{
	InputState& in = Input();
	int x, y;
	ClientFromWindow(window, motion.x, motion.y, &x, &y);
	in.mouseX = x;
	in.mouseY = y;
	if (g_warp.pending && std::fabs(motion.x - g_warp.x) < 1.5f && std::fabs(motion.y - g_warp.y) < 1.5f)
		g_warp.pending = false;
	else
	{
		// Relative motion is scaled like positions, so the pointer covers the same game distance.
		float sx, sy;
		gpu::WindowToGameScale(&sx, &sy);
		g_deltaRemainderX += motion.xrel * sx;
		g_deltaRemainderY += motion.yrel * sy;
		int dx = (int)std::lround(g_deltaRemainderX), dy = (int)std::lround(g_deltaRemainderY);
		g_deltaRemainderX -= (float)dx;
		g_deltaRemainderY -= (float)dy;
		in.deltaX += dx;
		in.deltaY += dy;
	}
	Post(ToHandle(window), WM_MOUSEMOVE, (WPARAM)ButtonFlags(), PointParam(x, y));
}

void SendButton(Window* window, Uint8 button, bool down, int clicks)
{
	InputState& in = Input();
	int x = in.mouseX, y = in.mouseY;
	struct Mapping
	{
		int vk;
		UINT down, up, doubleClick;
		WORD xButton;
	};
	Mapping mapping;
	switch (button)
	{
	case SDL_BUTTON_LEFT:
		mapping = {VK_LBUTTON, WM_LBUTTONDOWN, WM_LBUTTONUP, WM_LBUTTONDBLCLK, 0};
		break;
	case SDL_BUTTON_RIGHT:
		mapping = {VK_RBUTTON, WM_RBUTTONDOWN, WM_RBUTTONUP, WM_RBUTTONDBLCLK, 0};
		break;
	case SDL_BUTTON_MIDDLE:
		mapping = {VK_MBUTTON, WM_MBUTTONDOWN, WM_MBUTTONUP, WM_MBUTTONDBLCLK, 0};
		break;
	case SDL_BUTTON_X1:
		mapping = {VK_XBUTTON1, WM_XBUTTONDOWN, WM_XBUTTONUP, WM_XBUTTONDBLCLK, XBUTTON1};
		break;
	case SDL_BUTTON_X2:
		mapping = {VK_XBUTTON2, WM_XBUTTONDOWN, WM_XBUTTONUP, WM_XBUTTONDBLCLK, XBUTTON2};
		break;
	default:
		return;
	}
	SetVK(mapping.vk, down);
	UINT message = down ? mapping.down : mapping.up;
	// As in Windows, the second click of a double click is reported as a double-click message instead.
	if (down && clicks >= 2 && window->cls && (window->cls->style & CS_DBLCLKS))
		message = mapping.doubleClick;
	WPARAM wParam = (WPARAM)ButtonFlags();
	if (mapping.xButton)
		wParam |= (WPARAM)mapping.xButton << 16;
	Post(ToHandle(window), message, wParam, PointParam(x, y));
}

void HandleButton(Window* window, const SDL_MouseButtonEvent& button)
{
	int x, y;
	ClientFromWindow(window, button.x, button.y, &x, &y);
	Input().mouseX = x;
	Input().mouseY = y;
	SendButton(window, button.button, button.down, button.clicks);
}

void SendWheel(Window* window, int delta)
{
	if (delta == 0)
		return;
	InputState& in = Input();
	in.deltaWheel += delta;
	WPARAM wParam = ((WPARAM)(WORD)(short)delta << 16) | (WPARAM)(WORD)ButtonFlags();
	Post(ToHandle(window), WM_MOUSEWHEEL, wParam, PointParam(in.mouseX, in.mouseY));
}

void HandleWheel(Window* window, const SDL_MouseWheelEvent& wheel)
{
	float notches = wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -wheel.y : wheel.y;
	g_wheelRemainder += notches * WHEEL_DELTA;
	int delta = (int)g_wheelRemainder;
	g_wheelRemainder -= (float)delta;
	SendWheel(window, delta);
}

// How long a loss of focus must last before the game is told it was deactivated.
constexpr Uint64 kFocusLossGraceMs = 250;

void DeliverFocusLoss(Window* window)
{
	if (!g_focusLostAt || SDL_GetTicks() - g_focusLostAt < kFocusLossGraceMs)
		return;
	g_focusLostAt = 0;
	if (SDL_GetWindowFlags(window->sdl) & SDL_WINDOW_INPUT_FOCUS)
		return;
	HWND hwnd = ToHandle(window);
	SetAppActive(false);
	ReleaseAllInput();
	Post(hwnd, WM_ACTIVATE, WA_INACTIVE, 0);
	Post(hwnd, WM_ACTIVATEAPP, FALSE, 0);
	Post(hwnd, WM_KILLFOCUS, 0, 0);
}

void HandleWindowEvent(Window* window, const SDL_Event& event)
{
	HWND hwnd = ToHandle(window);
	switch (event.type)
	{
	case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
		Post(hwnd, WM_SYSCOMMAND, SC_CLOSE, 0);
		break;
	case SDL_EVENT_WINDOW_FOCUS_GAINED:
		// Focus that comes back within the grace period never was lost as far as the game can tell.
		if (g_focusLostAt)
		{
			g_focusLostAt = 0;
			break;
		}
		SetAppActive(true);
		Post(hwnd, WM_ACTIVATEAPP, TRUE, 0);
		Post(hwnd, WM_ACTIVATE, WA_ACTIVE, 0);
		Post(hwnd, WM_SETFOCUS, 0, 0);
		break;
	case SDL_EVENT_WINDOW_FOCUS_LOST:
		if (bw1::Headless())
			break;
		// Entering or leaving native fullscreen moves the window between Spaces, which can drop and
		// regain focus within a few frames. The loss is only passed on (by DeliverFocusLoss) if it lasts.
		if (!g_focusLostAt)
			g_focusLostAt = SDL_GetTicks() | 1;
		break;
	case SDL_EVENT_WINDOW_RESIZED:
		// The client area stays the size the game chose; the presented image is scaled to the window instead
		// (see gpu::CmdPresent), so the game never learns that the user resized or fullscreened the window.
		window->needsPaint = true;
		break;
	case SDL_EVENT_WINDOW_MINIMIZED:
		if (bw1::Headless())
			break;
		Post(hwnd, WM_SIZE, SIZE_MINIMIZED, 0);
		break;
	case SDL_EVENT_WINDOW_RESTORED:
		Post(hwnd, WM_SIZE, SIZE_RESTORED, PointParam(window->width, window->height));
		break;
	case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
		UpdateAspectRatio(window, false);
		break;
	case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
		UpdateAspectRatio(window, true);
		break;
	case SDL_EVENT_WINDOW_EXPOSED:
		window->needsPaint = true;
		break;
	case SDL_EVENT_WINDOW_MOUSE_LEAVE:
		if (window->trackLeave)
		{
			window->trackLeave = false;
			Post(hwnd, WM_MOUSELEAVE, 0, 0);
		}
		break;
	default:
		break;
	}
}

void Handle(const SDL_Event& event)
{
	Window* window = MainWindow();
	if (event.type == SDL_EVENT_QUIT)
	{
		if (window)
			Post(ToHandle(window), WM_SYSCOMMAND, SC_CLOSE, 0);
		else
			PostQuitMessage(0);
		return;
	}
	if (!window || !window->sdl)
		return;
	SDL_WindowID id = SDL_GetWindowID(window->sdl);
	if (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST)
	{
		if (event.window.windowID == id)
			HandleWindowEvent(window, event);
		return;
	}
	switch (event.type)
	{
	case SDL_EVENT_KEY_DOWN:
	case SDL_EVENT_KEY_UP:
		if (event.key.windowID == id)
			HandleKey(window, event.key);
		break;
	case SDL_EVENT_TEXT_INPUT:
		if (event.text.windowID == id)
			PostText(window, event.text.text);
		break;
	case SDL_EVENT_MOUSE_MOTION:
		if (event.motion.windowID == id)
			HandleMotion(window, event.motion);
		break;
	case SDL_EVENT_MOUSE_BUTTON_DOWN:
	case SDL_EVENT_MOUSE_BUTTON_UP:
		if (event.button.windowID == id)
			HandleButton(window, event.button);
		break;
	case SDL_EVENT_MOUSE_WHEEL:
		if (event.wheel.windowID == id)
			HandleWheel(window, event.wheel);
		break;
	default:
		break;
	}
}

void ApplyCursor()
{
	if (Headless() || !g_cursorSet)
		return;
	if (g_cursor && g_showCount >= 0)
		SDL_ShowCursor();
	else
		SDL_HideCursor();
}

void WarpTo(int x, int y)
{
	Window* window = MainWindow();
	if (!window || !window->sdl)
		return;
	float wx, wy;
	WindowFromClient(window, (float)x, (float)y, &wx, &wy);
	g_warp = {true, wx, wy};
	SDL_WarpMouseInWindow(window->sdl, wx, wy);
}

// Scripted input for automated runs: BW1_INPUT_SCRIPT=<file>. One action per line, injected as SDL events
// from the pump so the game sees what a person at the keyboard would produce. Coordinates are game space
// (the letterboxed back buffer); "#" starts a comment.
//   wait <ms>               pause the script
//   text <utf8>             SDL text input (what typing a name produces; key-down alone does not type)
//   key <SDL key name>      press and release, e.g. Return, Escape, F1, A
//   key <name>+<name>       press together, e.g. Left Ctrl+S
//   move <x> <y>
//   click <x> <y> [left|right|middle]
//   drag <x1> <y1> <x2> <y2> [left|right|middle]
//   down <x> <y> [left|right|middle]    press and keep the button held (several may be held at once)
//   up <x> <y> [left|right|middle]
//   dblclick <x> <y> [left|right|middle]
//   wheel <notches>         positive scrolls away from the user
//   shot <path>             save the next presented frame as a PNG
//   quit                    post SDL_EVENT_QUIT
namespace script
{
struct Step
{
	enum Kind
	{
		WAIT,
		TEXT,
		KEY,
		MOVE,
		BUTTON,
		WHEEL,
		SHOT,
		QUIT
	} kind = WAIT;
	int delayMs = 0; // before the next step
	std::string text;
	float x = 0, y = 0;
	int button = SDL_BUTTON_LEFT;
	bool down = false;
	int clicks = 1;
};

std::vector<Step> g_steps;
size_t g_next = 0;
Uint64 g_resumeAt = 0;
bool g_loaded = false;

constexpr int kPressMs = 60;
constexpr int kDragSteps = 8;

void Add(Step::Kind kind, int delayMs, float x = 0, float y = 0)
{
	Step step;
	step.kind = kind;
	step.delayMs = delayMs;
	step.x = x;
	step.y = y;
	g_steps.push_back(step);
}

int ParseButton(const std::string& which)
{
	if (which == "right")
		return SDL_BUTTON_RIGHT;
	if (which == "middle")
		return SDL_BUTTON_MIDDLE;
	return SDL_BUTTON_LEFT;
}

void AddButton(float x, float y, int button, bool down, int delayMs, int clicks = 1)
{
	Step step;
	step.clicks = clicks;
	step.kind = Step::BUTTON;
	step.delayMs = delayMs;
	step.x = x;
	step.y = y;
	step.button = button;
	step.down = down;
	g_steps.push_back(step);
}

void Load()
{
	g_loaded = true;
	const char* path = getenv("BW1_INPUT_SCRIPT");
	if (!path || !*path)
		return;
	std::ifstream file(path);
	if (!file)
	{
		fprintf(stderr, "bw1-input: cannot read %s\n", path);
		return;
	}
	std::string line;
	int lineNumber = 0;
	while (std::getline(file, line))
	{
		++lineNumber;
		bool isText = line.compare(0, 5, "text ") == 0;
		size_t hash = isText ? std::string::npos : line.find('#');
		if (hash != std::string::npos)
			line.erase(hash);
		std::istringstream words(line);
		std::string verb;
		if (!(words >> verb))
			continue;
		if (verb == "wait")
		{
			int ms = 0;
			words >> ms;
			Add(Step::WAIT, ms);
		}
		else if (verb == "text" || verb == "shot")
		{
			std::string rest;
			std::getline(words, rest);
			size_t first = rest.find_first_not_of(' ');
			rest = first == std::string::npos ? "" : rest.substr(first);
			Step step;
			step.kind = verb == "text" ? Step::TEXT : Step::SHOT;
			step.delayMs = 50;
			step.text = rest;
			g_steps.push_back(step);
		}
		else if (verb == "key")
		{
			std::string names;
			std::getline(words >> std::ws, names);
			names.erase(names.find_last_not_of(" \t\r") + 1);
			std::vector<Step> held;
			for (size_t start = 0, plus; start < names.size(); start = plus + 1)
			{
				plus = std::min(names.find('+', start + 1), names.size());
				Step step;
				step.kind = Step::KEY;
				step.text = names.substr(start, plus - start);
				step.down = true;
				step.delayMs = kPressMs;
				g_steps.push_back(step);
				held.push_back(step);
			}
			for (; !held.empty(); held.pop_back())
			{
				held.back().down = false;
				held.back().delayMs = 50;
				g_steps.push_back(held.back());
			}
		}
		else if (verb == "move")
		{
			float x = 0, y = 0;
			words >> x >> y;
			Add(Step::MOVE, 50, x, y);
		}
		else if (verb == "click" || verb == "drag")
		{
			float x = 0, y = 0, x2 = 0, y2 = 0;
			words >> x >> y;
			if (verb == "drag")
				words >> x2 >> y2;
			else
				x2 = x, y2 = y;
			std::string which;
			words >> which;
			int button = ParseButton(which);
			Add(Step::MOVE, kPressMs, x, y);
			AddButton(x, y, button, true, kPressMs);
			for (int i = 1; i <= kDragSteps && verb == "drag"; ++i)
				Add(Step::MOVE, 20, x + (x2 - x) * i / kDragSteps, y + (y2 - y) * i / kDragSteps);
			AddButton(x2, y2, button, false, 50);
		}
		else if (verb == "down" || verb == "up" || verb == "dblclick")
		{
			float x = 0, y = 0;
			std::string which;
			words >> x >> y >> which;
			int button = ParseButton(which);
			Add(Step::MOVE, kPressMs, x, y);
			if (verb == "dblclick")
			{
				AddButton(x, y, button, true, kPressMs);
				AddButton(x, y, button, false, kPressMs);
				AddButton(x, y, button, true, kPressMs, 2);
				AddButton(x, y, button, false, 50, 2);
			}
			else
				AddButton(x, y, button, verb == "down", kPressMs);
		}
		else if (verb == "wheel")
		{
			float notches = 0;
			words >> notches;
			Add(Step::WHEEL, 50, 0, notches);
		}
		else if (verb == "quit")
			Add(Step::QUIT, 0);
		else
			fprintf(stderr, "bw1-input: %s:%d: unknown action '%s'\n", path, lineNumber, verb.c_str());
	}
}

// Game-space point to the window coordinates SDL reports mouse events in, so a script keeps working at any
// window size. Aims at the middle of the game pixel, which survives the round trip through
// ClientFromWindow.
void ToWindow(Window* window, float gx, float gy, float* wx, float* wy)
{
	WindowFromClient(window, gx + 0.5f, gy + 0.5f, wx, wy);
}

void Execute(const Step& step, Window* window)
{
	SDL_WindowID id = SDL_GetWindowID(window->sdl);
	SDL_Event event;
	SDL_zero(event);
	switch (step.kind)
	{
	case Step::WAIT:
		break;
	case Step::TEXT:
		event.type = SDL_EVENT_TEXT_INPUT;
		event.text.windowID = id;
		event.text.text = SDL_strdup(step.text.c_str()); // owned by the event queue from here on
		SDL_PushEvent(&event);
		break;
	case Step::KEY:
	{
		SDL_Scancode scancode = SDL_GetScancodeFromName(step.text.c_str());
		if (scancode == SDL_SCANCODE_UNKNOWN)
		{
			SDL_Keycode key = SDL_GetKeyFromName(step.text.c_str());
			if (key != SDLK_UNKNOWN)
				scancode = SDL_GetScancodeFromKey(key, nullptr);
		}
		if (scancode == SDL_SCANCODE_UNKNOWN)
		{
			fprintf(stderr, "bw1-input: unknown key '%s'\n", step.text.c_str());
			break;
		}
		event.type = step.down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
		event.key.windowID = id;
		event.key.scancode = scancode;
		event.key.key = SDL_GetKeyFromScancode(scancode, SDL_KMOD_NONE, false);
		event.key.down = step.down;
		SDL_PushEvent(&event);
		break;
	}
	case Step::MOVE:
	{
		float wx, wy;
		ToWindow(window, step.x, step.y, &wx, &wy);
		event.type = SDL_EVENT_MOUSE_MOTION;
		event.motion.windowID = id;
		event.motion.x = wx;
		event.motion.y = wy;
		// A real pointer reports how far it moved; DirectInput's relative deltas come from that.
		static float lastX = wx, lastY = wy;
		event.motion.xrel = wx - lastX;
		event.motion.yrel = wy - lastY;
		lastX = wx;
		lastY = wy;
		SDL_PushEvent(&event);
		break;
	}
	case Step::BUTTON:
	{
		float wx, wy;
		ToWindow(window, step.x, step.y, &wx, &wy);
		event.type = step.down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
		event.button.windowID = id;
		event.button.button = (Uint8)step.button;
		event.button.down = step.down;
		event.button.clicks = (Uint8)step.clicks;
		event.button.x = wx;
		event.button.y = wy;
		SDL_PushEvent(&event);
		break;
	}
	case Step::WHEEL:
	{
		event.type = SDL_EVENT_MOUSE_WHEEL;
		event.wheel.windowID = id;
		event.wheel.y = step.y;
		event.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
		SDL_PushEvent(&event);
		break;
	}
	case Step::SHOT:
		gpu::SaveNextPresent(step.text.c_str());
		break;
	case Step::QUIT:
		event.type = SDL_EVENT_QUIT;
		SDL_PushEvent(&event);
		break;
	}
}

bool Active() { return g_next < g_steps.size(); }

// Runs every step that is due. Called by the pump, on the UI thread.
void Run()
{
	if (!g_loaded)
		Load();
	Window* window = MainWindow();
	if (!window || !window->sdl)
		return;
	while (Active())
	{
		Uint64 now = SDL_GetTicks();
		if (now < g_resumeAt)
			return;
		const Step& step = g_steps[g_next++];
		Execute(step, window);
		g_resumeAt = now + (Uint64)step.delayMs;
	}
}
} // namespace script
} // namespace

InputState& Input()
{
	static InputState state;
	return state;
}

// Drydock uses a US keyboard for WM_CHAR regardless of the host layout.
// HandleKey already sends the non-printing characters.
static int ReplayCharacter(int vk, bool shift, bool caps)
{
	if (vk >= 'A' && vk <= 'Z')
		return shift != caps ? vk : vk + ('a' - 'A');
	if (vk >= '0' && vk <= '9')
		return shift ? ")!@#$%^&*("[vk - '0'] : vk;
	if (vk == VK_SPACE)
		return ' ';
	if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
		return '0' + vk - VK_NUMPAD0;
	if (vk >= VK_MULTIPLY && vk <= VK_DIVIDE && vk != VK_SEPARATOR)
		return "*+ -./"[vk - VK_MULTIPLY];
	if (vk >= 0xBA && vk <= 0xC0)
		return (shift ? ":+<_>?~" : ";=,-./`")[vk - 0xBA];
	if (vk >= 0xDB && vk <= 0xDE)
		return (shift ? "{|}\"" : "[\\]'")[vk - 0xDB];
	return 0;
}

// The replay uses game pixels, Win32 wheel units and PC scan codes. Avoid a
// round trip through host pointer warps, keyboard layout and window scaling.
static void ApplyInput(Window* window, const FrameReplay::Event& e, unsigned hz, bool doubleClicks)
{
	static int lastButton = -1, lastX, lastY;
	static unsigned lastFrame;
	static bool caps;
	InputState& in = Input();
	if (e.kind == "move" || e.kind == "relative")
	{
		// Like Drydock's DirectInput, measure from the last input: the game moves the pointer itself while it
		// drags the land.
		static POINT last{in.mouseX, in.mouseY};
		const bool relative = e.kind == "relative";
		in.deltaX += relative ? e.a : e.a - last.x;
		in.deltaY += relative ? e.b : e.b - last.y;
		MovePointer(window, relative ? in.mouseX + e.a : e.a, relative ? in.mouseY + e.b : e.b);
		last = {in.mouseX, in.mouseY};
		Post(ToHandle(window), WM_MOUSEMOVE, ButtonFlags(), PointParam(in.mouseX, in.mouseY));
	}
	else if (e.kind == "button")
	{
		constexpr Uint8 buttons[] = {SDL_BUTTON_LEFT, SDL_BUTTON_RIGHT, SDL_BUTTON_MIDDLE,
		                             SDL_BUTTON_X1, SDL_BUTTON_X2};
		if (e.a < 0 || e.a >= (int)std::size(buttons))
			std::abort();
		bool twice = false;
		if (e.b && e.a < 3 && doubleClicks)
		{
			const auto* replay = FrameReplay::Get();
			const bool quick = replay ? replay->WithinDoubleClickTime(lastFrame, e.after) : e.after - lastFrame <= hz / 2;
			twice = lastButton == e.a && quick &&
			        std::abs(in.mouseX - lastX) <= 2 && std::abs(in.mouseY - lastY) <= 2;
			lastButton = twice ? -1 : e.a;
			lastX = in.mouseX;
			lastY = in.mouseY;
			lastFrame = e.after;
		}
		SendButton(window, buttons[e.a], e.b, twice ? 2 : 1);
	}
	else if (e.kind == "wheel")
		SendWheel(window, e.a);
	else if (e.kind == "key")
	{
		const KeyInfo* info = KeyFromSet1(e.b, e.c);
		if (!info || info->vk != e.a)
			info = KeyFromVK(e.a);
		if (!info)
		{
			fprintf(stderr, "bw1-frame: unknown virtual key %d at %u\n", e.a, e.after);
			std::abort();
		}
		SDL_KeyboardEvent key{};
		key.scancode = info->scancode;
		key.down = e.d;
		key.repeat = key.down && in.vkDown[info->vk];
		key.mod = (in.vkDown[VK_SHIFT] ? SDL_KMOD_SHIFT : 0) | (in.vkDown[VK_MENU] ? SDL_KMOD_ALT : 0) |
		          (in.vkDown[VK_CONTROL] ? SDL_KMOD_CTRL : 0);
		HandleKey(window, key);
		if (key.down && !(key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT)))
		{
			if (info->vk == VK_CAPITAL && !key.repeat)
				caps = !caps;
			if (int ch = ReplayCharacter(info->vk, key.mod & SDL_KMOD_SHIFT, caps))
				Post(ToHandle(window), WM_CHAR, ch, 1);
		}
	}
	else if (e.kind != "focus") // Drydock tracks host focus without deactivating the game.
		std::abort();
}

static void ReplayInput(FrameReplay& replay, Window* window)
{
	static size_t cursor = 0;
	unsigned frame = replay.Frame();
	while (cursor < replay.events.size() && replay.events[cursor].after <= frame)
	{
		const auto& e = replay.events[cursor++];
		if (e.after != frame)
			fprintf(stderr, "bw1-frame: input for %u delivered at %u\n", e.after, frame);
		ApplyInput(window, e, replay.hz, replay.doubleClicks);
	}
}

#ifdef BW1_UNREAL_BRIDGE
static void ReleaseBridgeInput(Window* window)
{
	InputState& in = Input();
	constexpr std::pair<int, Uint8> buttons[] = {
		{VK_LBUTTON, SDL_BUTTON_LEFT}, {VK_RBUTTON, SDL_BUTTON_RIGHT}, {VK_MBUTTON, SDL_BUTTON_MIDDLE}};
	for (auto [vk, button] : buttons)
		if (in.vkDown[vk])
			SendButton(window, button, false, 1);
	// The generic Shift, Ctrl and Alt follow from their left and right halves.
	for (int vk = VK_BACK; vk < 256; ++vk)
		if (const KeyInfo* info = in.vkDown[vk] ? KeyFromVK(vk) : nullptr; info && info->vk == vk)
		{
			SDL_KeyboardEvent key{};
			key.scancode = info->scancode;
			HandleKey(window, key);
		}
	ReleaseAllInput();
}

// Windows tells where the cursor is, which stops at the edges of the screen, separately from how far
// the mouse moved, which only DirectInput reports.
static void BridgeInput(Window* window, const wire::Event& e)
{
	InputState& in = Input();
	// Double clicks are recognised by the time of the messages.
	const auto apply = [&](const char* kind)
	{
		constexpr unsigned kMillisecondsPerSecond = 1000;
		ApplyInput(window, {(unsigned)(bridge::Now() / 1000000), kind, e.a, e.b, e.c, e.d}, kMillisecondsPerSecond,
		           true);
	};
	switch (e.kind)
	{
	case wire::kEventMove:
		MovePointer(window, e.a, e.b);
		Post(ToHandle(window), WM_MOUSEMOVE, ButtonFlags(), PointParam(in.mouseX, in.mouseY));
		break;
	case wire::kEventRelative:
		in.deltaX += e.a;
		in.deltaY += e.b;
		break;
	case wire::kEventButton:
		apply("button");
		break;
	case wire::kEventWheel:
		apply("wheel");
		break;
	case wire::kEventKey:
		apply("key");
		break;
	case wire::kEventFocus:
		// The game is not told, or it would stop to draw. It must not go on with what was held down.
		if (!e.a)
			ReleaseBridgeInput(window);
		break;
	default:
		fprintf(stderr, "bw1: unknown bridge event %u\n", e.kind);
		std::abort();
	}
}
#endif

void SetAppActive(bool active) { g_appActive = active; }
bool AppActive() { return g_appActive; }

void Pump(int waitMs)
{
	if (!IsUIThread())
		return;
	if (g_deferredWarp.exchange(false))
		WarpTo(g_deferredWarpX, g_deferredWarpY);
	auto* replay = FrameReplay::Get();
	bool external = replay != nullptr;
#ifdef BW1_UNREAL_BRIDGE
	external |= bridge::Active();
#endif
	if (replay)
	{
		if (Window* window = MainWindow())
			ReplayInput(*replay, window);
	}
#ifdef BW1_UNREAL_BRIDGE
	else if (bridge::Active())
	{
		if (Window* window = MainWindow())
			bridge::PumpInput([](const wire::Event& e, void* target) {
				BridgeInput(static_cast<Window*>(target), e);
			}, window);
	}
#endif
	else
		script::Run();
	// A pending script step must not wait behind a long blocking wait for events.
	if (waitMs > 10 && (script::Active() || g_focusLostAt))
		waitMs = 10;
	SDL_Event event;
	bool have = waitMs > 0 ? SDL_WaitEventTimeout(&event, waitMs) : SDL_PollEvent(&event);
	while (have)
	{
		if (!external || event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
			Handle(event);
		have = SDL_PollEvent(&event);
	}
	if (g_focusLostAt)
		if (Window* window = MainWindow(); window && window->sdl)
			DeliverFocusLoss(window);
}
} // namespace bw1::user32

namespace bw1
{
SDL_Window* MainSDLWindow()
{
	user32::Window* window = user32::MainWindow();
	return window ? window->sdl : nullptr;
}

void PumpSDLEvents() { user32::Pump(0); }
} // namespace bw1

using namespace bw1::user32;

extern "C"
{
SHORT WINAPI GetAsyncKeyState(int vKey) { return Input().vkDown[vKey & 0xFF] ? (SHORT)0x8000 : 0; }

SHORT WINAPI GetKeyState(int nVirtKey) { return GetAsyncKeyState(nVirtKey); }

BOOL WINAPI GetKeyboardState(PBYTE lpKeyState)
{
	for (int vk = 0; vk < 256; ++vk)
		lpKeyState[vk] = Input().vkDown[vk] ? 0x80 : 0;
	return TRUE;
}

static int KeyName(LONG lParam, char* out, int size)
{
	const KeyInfo* key = KeyFromSet1((uint8_t)(lParam >> 16), (lParam >> 24) & 1);
	if (!key || size <= 0)
		return 0;
	const char* name = key->name;
	// Bit 25 asks for the name without the left/right distinction.
	if (lParam & (1 << 25))
	{
		if (key->vk == VK_LSHIFT || key->vk == VK_RSHIFT)
			name = "Shift";
		else if (key->vk == VK_LCONTROL || key->vk == VK_RCONTROL)
			name = "Ctrl";
		else if (key->vk == VK_LMENU || key->vk == VK_RMENU)
			name = "Alt";
	}
	int length = (int)strlen(name);
	if (length > size - 1)
		length = size - 1;
	memcpy(out, name, length);
	out[length] = 0;
	return length;
}

int WINAPI GetKeyNameTextA(LONG lParam, LPSTR lpString, int cchSize) { return KeyName(lParam, lpString, cchSize); }

int WINAPI GetKeyNameTextW(LONG lParam, LPWSTR lpString, int cchSize)
{
	char name[32];
	int length = KeyName(lParam, name, std::min<int>(cchSize, sizeof(name)));
	for (int i = 0; i <= length; ++i)
		lpString[i] = (unsigned char)name[i];
	return length;
}

HKL WINAPI GetKeyboardLayout(DWORD idThread)
{
	(void)idThread;
	return reinterpret_cast<HKL>((uintptr_t)0x04090409); // English (United States)
}

UINT WINAPI GetKeyboardLayoutList(int nBuff, HKL* lpList)
{
	if (nBuff > 0)
		lpList[0] = GetKeyboardLayout(0);
	return 1;
}

BOOL WINAPI GetKeyboardLayoutNameA(LPSTR pwszKLID)
{
	strcpy(pwszKLID, "00000409");
	return TRUE;
}

BOOL WINAPI MessageBeep(UINT uType)
{
	(void)uType;
	return TRUE;
}

BOOL WINAPI GetCursorPos(LPPOINT lpPoint)
{
	// The game's mouse thread polls the cursor whenever the first thread leaves it the time. The game skips
	// movements that follow another too soon.
	if (auto* replay = bw1::FrameReplay::Get(); replay && !IsUIThread())
		replay->AwaitMoment(bw1::FrameReplay::kCursorPoll);
	lpPoint->x = Input().mouseX;
	lpPoint->y = Input().mouseY;
	return TRUE;
}

BOOL WINAPI SetCursorPos(int X, int Y)
{
	if (const Window* window = MainWindow())
		MovePointer(window, X, Y);
	else
	{
		Input().mouseX = X;
		Input().mouseY = Y;
	}
	X = Input().mouseX;
	Y = Input().mouseY;
#ifdef BW1_UNREAL_BRIDGE
	if (bw1::bridge::Active())
	{
		bw1::bridge::CursorSet();
		if (Window* window = MainWindow())
			Post(ToHandle(window), WM_MOUSEMOVE, ButtonFlags(), PointParam(X, Y));
	}
#endif
	// Even a hidden SDL window can warp the desktop pointer. Keep the
	// virtual cursor above, but never perform or queue a host warp.
	if (bw1::Headless())
		return TRUE;
	if (IsUIThread())
		WarpTo(X, Y);
	else
	{
		g_deferredWarpX = X;
		g_deferredWarpY = Y;
		g_deferredWarp = true;
	}
	return TRUE;
}

HCURSOR WINAPI SetCursor(HCURSOR hCursor)
{
	HCURSOR previous = g_cursor;
	g_cursor = hCursor;
	g_cursorSet = true;
	if (IsUIThread())
		ApplyCursor();
	return previous;
}

HCURSOR WINAPI GetCursor(void) { return g_cursor; }

int WINAPI ShowCursor(BOOL bShow)
{
	g_showCount += bShow ? 1 : -1;
	g_cursorSet = true;
	if (IsUIThread())
		ApplyCursor();
	return g_showCount;
}

HWND WINAPI SetCapture(HWND hWnd)
{
	HWND previous = g_capture;
	g_capture = hWnd;
	if (IsUIThread() && !bw1::Headless())
		SDL_CaptureMouse(true);
	return previous;
}

BOOL WINAPI ReleaseCapture(void)
{
	g_capture = nullptr;
	if (IsUIThread() && !bw1::Headless())
		SDL_CaptureMouse(false);
	return TRUE;
}

HWND WINAPI GetCapture(void) { return g_capture; }

BOOL WINAPI TrackMouseEvent(LPTRACKMOUSEEVENT lpEventTrack)
{
	Window* window = Find(lpEventTrack->hwndTrack);
	if (!window)
		return FALSE;
	DWORD flags = lpEventTrack->dwFlags;
	if (flags & TME_HOVER)
		BW1_UNIMPLEMENTED("TrackMouseEvent(TME_HOVER)");
	if (flags & TME_QUERY)
	{
		lpEventTrack->dwFlags = window->trackLeave ? TME_LEAVE : 0;
		return TRUE;
	}
	if (flags & TME_LEAVE)
		window->trackLeave = !(flags & TME_CANCEL);
	return TRUE;
}

BOOL WINAPI _TrackMouseEvent(LPTRACKMOUSEEVENT lpEventTrack) { return TrackMouseEvent(lpEventTrack); }
} // extern "C"
