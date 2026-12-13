// Windows, window classes, system metrics, the (virtual) display mode, and the resource loaders.
//
// The game's one top-level window is one SDL window. In SDL the window is its client area, so the
// non-client frame does not exist: AdjustWindowRect is the identity, and the client origin is the origin
// of the virtual screen (ClientToScreen(0,0) == (0,0)), which keeps DirectDraw's windowed "primary surface"
// the same size as the window.
#include "headless.h"
#include "user32_internal.h"

#include <memory>

namespace bw1::user32
{

namespace
{
Immortal<std::mutex> g_lockStorage; // immortal, see immortal.h
std::mutex& g_lock = g_lockStorage.get();
std::map<HWND, std::unique_ptr<Window>> g_windows;
std::vector<std::unique_ptr<WindowClass>> g_classes;
bool g_sdlReady = false;
std::thread::id g_uiThread;

struct DisplayMode
{
	int width = 0, height = 0, bitsPerPixel = 32;
	bool valid = false;
} g_mode;
DisplayMode g_desktop;

int g_iconObject, g_cursorObject, g_acceleratorObject;

bool EqualNoCase(const std::string& a, const char* b)
{
	return SDL_strcasecmp(a.c_str(), b) == 0;
}

const WindowClass* FindClass(LPCSTR name)
{
	std::lock_guard<std::mutex> guard(g_lock);
	for (auto& cls : g_classes)
	{
		if (((uintptr_t)name >> 16) == 0 ? cls->atom == (ATOM)(uintptr_t)name : EqualNoCase(cls->name, name))
			return cls.get();
	}
	return nullptr;
}

void ReadDesktop()
{
	if (g_desktop.valid)
		return;
	EnsureSDL();
	SDL_Rect bounds = {0, 0, 1024, 768};
	SDL_GetDisplayBounds(SDL_GetPrimaryDisplay(), &bounds);
	std::lock_guard<std::mutex> guard(g_lock);
	g_desktop = {bounds.w, bounds.h, 32, true};
	if (!g_mode.valid)
		g_mode = g_desktop;
}

SDL_Rect DisplayBounds()
{
	SDL_Rect bounds = {0, 0, 0, 0};
	SDL_GetDisplayBounds(SDL_GetPrimaryDisplay(), &bounds);
	return bounds;
}

void ApplyStyle(Window* window)
{
	if (!window->sdl)
		return;
	// The window stays an ordinary decorated, non-topmost window whatever style the game asks for.
}

// Gives the SDL window a new client size, as SetWindowPos would, and tells the window about it.
void Resize(Window* window, int width, int height)
{
	if (width == window->width && height == window->height)
		return;
	// The client area is the game's render resolution and stays what the game asked for, whatever size the
	// window system gives the window (the user may resize it, or take it fullscreen).
	if (window->sdl && !(SDL_GetWindowFlags(window->sdl) & SDL_WINDOW_FULLSCREEN))
	{
		UpdateAspectRatio(window, false); // the old ratio must not bend the new size
		SDL_SetWindowSize(window->sdl, width, height);
		SDL_SyncWindow(window->sdl);
	}
	window->width = width;
	window->height = height;
	UpdateAspectRatio(window, true);
	SendTo(ToHandle(window), WM_SIZE, SIZE_RESTORED, MAKELPARAM((WORD)width, (WORD)height));
}
} // namespace

void EnsureSDL()
{
	std::lock_guard<std::mutex> guard(g_lock);
	if (g_sdlReady)
		return;
	// Only Cmd-Q and the window's own close request end the game; SDL must not add a quit of its own.
	SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
	if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS))
	{
		fprintf(stderr, "bw1: SDL_Init failed: %s\n", SDL_GetError());
		abort();
	}
	g_uiThread = std::this_thread::get_id();
	g_sdlReady = true;
}

void UpdateAspectRatio(Window* window, bool constrain)
{
	if (!window->sdl || window->width <= 0 || window->height <= 0)
		return;
	if (SDL_GetWindowFlags(window->sdl) & SDL_WINDOW_FULLSCREEN)
		constrain = false;
	float ratio = constrain ? (float)window->width / window->height : 0.0f;
	SDL_SetWindowAspectRatio(window->sdl, ratio, ratio);
}

bool IsUIThread() { return g_sdlReady && std::this_thread::get_id() == g_uiThread; }

Window* Find(HWND hwnd)
{
	if (!hwnd)
		return nullptr;
	std::lock_guard<std::mutex> guard(g_lock);
	auto it = g_windows.find(hwnd);
	return it == g_windows.end() ? nullptr : it->second.get();
}

Window* MainWindow()
{
	std::lock_guard<std::mutex> guard(g_lock);
	for (auto& entry : g_windows)
		if (entry.second->sdl)
			return entry.second.get();
	return nullptr;
}

Window* FindPendingPaint(HWND filter, std::thread::id thread)
{
	std::lock_guard<std::mutex> guard(g_lock);
	for (auto& entry : g_windows)
	{
		Window* window = entry.second.get();
		if (window->needsPaint && window->visible && (filter ? entry.first == filter : window->owner == thread))
			return window;
	}
	return nullptr;
}

LRESULT SendTo(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	Window* window = Find(hwnd);
	if (!window)
		return 0;
	return (window->proc ? window->proc : DefWindowProcA)(hwnd, message, wParam, lParam);
}

void GetVirtualDisplayMode(int* width, int* height, int* bitsPerPixel)
{
	ReadDesktop();
	std::lock_guard<std::mutex> guard(g_lock);
	*width = g_mode.width;
	*height = g_mode.height;
	*bitsPerPixel = g_mode.bitsPerPixel;
}

void SetVirtualDisplayMode(int width, int height, int bitsPerPixel)
{
	ReadDesktop();
	std::lock_guard<std::mutex> guard(g_lock);
	g_mode.width = width;
	g_mode.height = height;
	g_mode.bitsPerPixel = bitsPerPixel;
}

Window* AddVirtualWindow(std::unique_ptr<Window> window)
{
	Window* raw = window.get();
	std::lock_guard<std::mutex> guard(g_lock);
	g_windows[ToHandle(raw)] = std::move(window);
	return raw;
}

void RemoveWindow(HWND hwnd)
{
	std::lock_guard<std::mutex> guard(g_lock);
	g_windows.erase(hwnd);
}
} // namespace bw1::user32

using namespace bw1::user32;

extern "C"
{
// --- classes ----------------------------------------------------------------------------------------------

ATOM WINAPI RegisterClassA(const WNDCLASSA* lpWndClass)
{
	if (FindClass(lpWndClass->lpszClassName))
	{
		SetLastError(1410); // ERROR_CLASS_ALREADY_EXISTS
		return 0;
	}
	std::lock_guard<std::mutex> guard(g_lock);
	auto cls = std::make_unique<WindowClass>();
	cls->name = lpWndClass->lpszClassName;
	cls->atom = (ATOM)(0xC000 + g_classes.size());
	cls->style = lpWndClass->style;
	cls->proc = lpWndClass->lpfnWndProc;
	cls->icon = lpWndClass->hIcon;
	cls->cursor = lpWndClass->hCursor;
	ATOM atom = cls->atom;
	g_classes.push_back(std::move(cls));
	return atom;
}

// --- windows ----------------------------------------------------------------------------------------------

HWND WINAPI CreateWindowExA(DWORD dwExStyle, LPCSTR lpClassName, LPCSTR lpWindowName, DWORD dwStyle, int X, int Y,
                            int nWidth, int nHeight, HWND hWndParent, HMENU hMenu, HINSTANCE hInstance, LPVOID lpParam)
{
	(void)X;
	(void)Y; // the virtual desktop has no meaningful position for the window (see the file comment)
	const WindowClass* cls = FindClass(lpClassName);
	if (!cls)
	{
		SetLastError(1407); // ERROR_CANNOT_FIND_WND_CLASS
		return nullptr;
	}
	if (hWndParent)
		BW1_UNIMPLEMENTED("CreateWindowExA for a child window");
	if (MainWindow())
		BW1_UNIMPLEMENTED("CreateWindowExA for a second top-level window");
	EnsureSDL();

	auto window = std::make_unique<Window>();
	window->cls = cls;
	window->proc = cls->proc;
	window->style = dwStyle;
	window->exStyle = dwExStyle;
	window->text = lpWindowName ? lpWindowName : "";
	window->width = nWidth == CW_USEDEFAULT ? 800 : nWidth;
	window->height = nHeight == CW_USEDEFAULT ? 600 : nHeight;
	window->instance = hInstance;
	window->owner = std::this_thread::get_id();

	SDL_PropertiesID props = SDL_CreateProperties();
	SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, window->text.c_str());
	SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, window->width);
	SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, window->height);
	SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_HIDDEN_BOOLEAN, true);
	SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN, true);
	window->sdl = SDL_CreateWindowWithProperties(props);
	SDL_DestroyProperties(props);
	if (!window->sdl)
	{
		fprintf(stderr, "bw1: SDL_CreateWindow failed: %s\n", SDL_GetError());
		return nullptr;
	}
	SDL_StartTextInput(window->sdl);
	if (bw1::WantFullscreen() && !bw1::Headless())
		SDL_SetWindowFullscreen(window->sdl, true);
	UpdateAspectRatio(window.get(), true);

	HWND hwnd = ToHandle(AddVirtualWindow(std::move(window)));
	CREATESTRUCTA create = {};
	create.lpCreateParams = lpParam;
	create.hInstance = hInstance;
	create.hMenu = hMenu;
	create.hwndParent = hWndParent;
	create.cx = nWidth;
	create.cy = nHeight;
	create.x = X;
	create.y = Y;
	create.style = (LONG)dwStyle;
	create.lpszName = lpWindowName;
	create.lpszClass = lpClassName;
	create.dwExStyle = dwExStyle;
	if (!SendTo(hwnd, WM_NCCREATE, 0, (LPARAM)&create) || SendTo(hwnd, WM_CREATE, 0, (LPARAM)&create) == -1)
	{
		DestroyWindow(hwnd);
		return nullptr;
	}
	Window* created = Find(hwnd);
	if (created)
	{
		SendTo(hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM((WORD)created->width, (WORD)created->height));
		SendTo(hwnd, WM_MOVE, 0, 0);
		if (dwStyle & WS_VISIBLE)
			ShowWindow(hwnd, SW_SHOW);
	}
	return hwnd;
}

BOOL WINAPI DestroyWindow(HWND hWnd)
{
	Window* window = Find(hWnd);
	if (!window)
		return FALSE;
	std::vector<HWND> controls;
	for (auto& control : window->controls)
		controls.push_back(control.second);
	SendTo(hWnd, WM_DESTROY, 0, 0);
	SendTo(hWnd, WM_NCDESTROY, 0, 0);
	for (HWND control : controls)
		DestroyWindow(control);
	PurgeMessages(hWnd);
	if (GetCapture() == hWnd)
		ReleaseCapture();
	SDL_Window* sdl = window->sdl;
	RemoveWindow(hWnd); // frees the Window
	if (sdl)
		SDL_DestroyWindow(sdl);
	return TRUE;
}

BOOL WINAPI IsWindow(HWND hWnd) { return Find(hWnd) != nullptr; }

BOOL WINAPI IsWindowVisible(HWND hWnd)
{
	Window* window = Find(hWnd);
	return window && window->visible;
}

BOOL WINAPI IsIconic(HWND hWnd)
{
	Window* window = Find(hWnd);
	return window && window->sdl && !bw1::Headless() && (SDL_GetWindowFlags(window->sdl) & SDL_WINDOW_MINIMIZED);
}

BOOL WINAPI EnableWindow(HWND hWnd, BOOL bEnable)
{
	Window* window = Find(hWnd);
	if (!window)
		return FALSE;
	bool wasDisabled = !window->enabled;
	window->enabled = bEnable != 0;
	return wasDisabled;
}

BOOL WINAPI ShowWindow(HWND hWnd, int nCmdShow)
{
	Window* window = Find(hWnd);
	if (!window)
		return FALSE;
	bool wasVisible = window->visible;
	switch (nCmdShow)
	{
	case SW_HIDE:
		window->visible = false;
		if (window->sdl)
			SDL_HideWindow(window->sdl);
		SendTo(hWnd, WM_SHOWWINDOW, FALSE, 0);
		break;
	case SW_MINIMIZE:
	case SW_SHOWMINIMIZED:
	case SW_SHOWMINNOACTIVE:
	case SW_FORCEMINIMIZE:
		window->visible = true;
		if (window->sdl && !bw1::Headless())
			SDL_MinimizeWindow(window->sdl);
		break;
	case SW_MAXIMIZE:
		BW1_UNIMPLEMENTED("ShowWindow(SW_MAXIMIZE)");
	default: // SW_SHOWNORMAL, SW_SHOW, SW_RESTORE, SW_SHOWNA, SW_SHOWNOACTIVATE, SW_SHOWDEFAULT
		window->visible = true;
		if (window->sdl && !bw1::Headless())
		{
			SDL_ShowWindow(window->sdl);
			if (SDL_GetWindowFlags(window->sdl) & SDL_WINDOW_MINIMIZED)
				SDL_RestoreWindow(window->sdl);
			if (nCmdShow != SW_SHOWNA && nCmdShow != SW_SHOWNOACTIVATE)
				SDL_RaiseWindow(window->sdl);
		}
		if (!wasVisible)
		{
			window->needsPaint = true;
			SendTo(hWnd, WM_SHOWWINDOW, TRUE, 0);
		}
		break;
	}
	return wasVisible;
}

BOOL WINAPI MoveWindow(HWND hWnd, int X, int Y, int nWidth, int nHeight, BOOL bRepaint)
{
	(void)bRepaint;
	Window* window = Find(hWnd);
	if (!window)
		return FALSE;
	if (!window->sdl)
	{
		window->x = X;
		window->y = Y;
	}
	Resize(window, nWidth, nHeight);
	return TRUE;
}

BOOL WINAPI SetWindowPos(HWND hWnd, HWND hWndInsertAfter, int X, int Y, int cx, int cy, UINT uFlags)
{
	Window* window = Find(hWnd);
	if (!window)
		return FALSE;
	if (!(uFlags & SWP_NOMOVE) && !window->sdl)
	{
		window->x = X;
		window->y = Y;
	}
	if (!(uFlags & SWP_NOSIZE))
		Resize(window, cx, cy);
	if (uFlags & SWP_SHOWWINDOW)
		ShowWindow(hWnd, SW_SHOW);
	if (uFlags & SWP_HIDEWINDOW)
		ShowWindow(hWnd, SW_HIDE);
	return TRUE;
}

BOOL WINAPI GetWindowRect(HWND hWnd, LPRECT lpRect)
{
	Window* window = Find(hWnd);
	if (!window)
		return FALSE;
	*lpRect = {window->x, window->y, window->x + window->width, window->y + window->height};
	return TRUE;
}

BOOL WINAPI GetClientRect(HWND hWnd, LPRECT lpRect)
{
	Window* window = Find(hWnd);
	if (!window)
		return FALSE;
	*lpRect = {0, 0, window->width, window->height};
	return TRUE;
}

BOOL WINAPI AdjustWindowRect(LPRECT lpRect, DWORD dwStyle, BOOL bMenu)
{
	(void)lpRect;
	(void)dwStyle;
	(void)bMenu; // there is no frame or menu bar around an SDL window's client area
	return TRUE;
}

BOOL WINAPI ClientToScreen(HWND hWnd, LPPOINT lpPoint)
{
	Window* window = Find(hWnd);
	if (!window)
		return FALSE;
	lpPoint->x += window->x;
	lpPoint->y += window->y;
	return TRUE;
}

BOOL WINAPI ScreenToClient(HWND hWnd, LPPOINT lpPoint)
{
	Window* window = Find(hWnd);
	if (!window)
		return FALSE;
	lpPoint->x -= window->x;
	lpPoint->y -= window->y;
	return TRUE;
}

HWND WINAPI GetFocus(void)
{
	Window* window = MainWindow();
	return window && AppActive() ? ToHandle(window) : nullptr;
}

BOOL WINAPI SetWindowTextA(HWND hWnd, LPCSTR lpString)
{
	Window* window = Find(hWnd);
	if (!window)
		return FALSE;
	window->text = lpString ? lpString : "";
	if (window->sdl)
		SDL_SetWindowTitle(window->sdl, window->text.c_str());
	return TRUE;
}

int WINAPI GetWindowTextA(HWND hWnd, LPSTR lpString, int nMaxCount)
{
	Window* window = Find(hWnd);
	if (!window || nMaxCount <= 0)
		return 0;
	int length = std::min<int>((int)window->text.size(), nMaxCount - 1);
	memcpy(lpString, window->text.data(), length);
	lpString[length] = 0;
	return length;
}

LONG WINAPI GetWindowLongA(HWND hWnd, int nIndex)
{
	Window* window = Find(hWnd);
	if (!window)
		return 0;
	switch (nIndex)
	{
	case GWL_STYLE:
		return (LONG)window->style;
	case GWL_EXSTYLE:
		return (LONG)window->exStyle;
	case GWL_USERDATA:
		return (LONG)window->userData;
	case GWL_ID:
		return window->id;
	}
	BW1_UNIMPLEMENTED("GetWindowLongA index");
}

LONG WINAPI SetWindowLongA(HWND hWnd, int nIndex, LONG dwNewLong)
{
	Window* window = Find(hWnd);
	if (!window)
		return 0;
	LONG previous;
	switch (nIndex)
	{
	case GWL_STYLE:
		previous = (LONG)window->style;
		window->style = (DWORD)dwNewLong;
		ApplyStyle(window);
		return previous;
	case GWL_EXSTYLE:
		previous = (LONG)window->exStyle;
		window->exStyle = (DWORD)dwNewLong;
		ApplyStyle(window);
		return previous;
	case GWL_USERDATA:
		previous = (LONG)window->userData;
		window->userData = dwNewLong;
		return previous;
	case GWL_ID:
		previous = window->id;
		window->id = dwNewLong;
		return previous;
	}
	BW1_UNIMPLEMENTED("SetWindowLongA index");
}

HMENU WINAPI GetMenu(HWND hWnd)
{
	(void)hWnd;
	return nullptr; // the game's window class names a menu resource; there is no menu bar natively
}

BOOL WINAPI SetMenu(HWND hWnd, HMENU hMenu)
{
	(void)hMenu;
	return Find(hWnd) != nullptr;
}

LRESULT WINAPI DefWindowProcA(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
	Window* window = Find(hWnd);
	switch (Msg)
	{
	case WM_NCCREATE:
		return TRUE;
	case WM_CLOSE:
		DestroyWindow(hWnd);
		return 0;
	case WM_SYSCOMMAND:
		switch (wParam & 0xFFF0)
		{
		case SC_CLOSE:
			SendTo(hWnd, WM_CLOSE, 0, 0);
			break;
		case SC_MINIMIZE:
			if (window && window->sdl && !bw1::Headless())
				SDL_MinimizeWindow(window->sdl);
			break;
		case SC_RESTORE:
			if (window && window->sdl)
				SDL_RestoreWindow(window->sdl);
			break;
		}
		return 0;
	case WM_PAINT:
		if (window)
			window->needsPaint = false;
		return 0;
	case WM_ERASEBKGND:
		return 1;
	case WM_SETTEXT:
		return SetWindowTextA(hWnd, (LPCSTR)lParam);
	case WM_GETTEXT:
		return GetWindowTextA(hWnd, (LPSTR)lParam, (int)wParam);
	case WM_GETTEXTLENGTH:
		return window ? (LRESULT)window->text.size() : 0;
	case WM_NCHITTEST:
		return HTCLIENT;
	case WM_MOUSEACTIVATE:
		return MA_ACTIVATE;
	case WM_QUERYENDSESSION:
		return TRUE;
	}
	return 0;
}

// --- system metrics and display modes ------------------------------------------------------------------

int WINAPI GetSystemMetrics(int nIndex)
{
	int width, height, bits;
	switch (nIndex)
	{
	case SM_CMOUSEBUTTONS:
		return 3;
	case SM_MOUSEWHEELPRESENT:
	case SM_MOUSEPRESENT:
	case SM_SAMEDISPLAYFORMAT:
	case SM_CMONITORS:
		return 1;
	case SM_SWAPBUTTON:
	case SM_DEBUG:
	case SM_SLOWMACHINE:
	case SM_NETWORK:
	case SM_DBCSENABLED:
	case SM_IMMENABLED:
	case 0x1000: // SM_REMOTESESSION
		return 0;
	case SM_CXSCREEN:
	case SM_CXFULLSCREEN:
	case SM_CXVIRTUALSCREEN:
		GetVirtualDisplayMode(&width, &height, &bits);
		return width;
	case SM_CYSCREEN:
	case SM_CYFULLSCREEN:
	case SM_CYVIRTUALSCREEN:
		GetVirtualDisplayMode(&width, &height, &bits);
		return height;
	case SM_XVIRTUALSCREEN:
	case SM_YVIRTUALSCREEN:
		return 0;
	}
	char what[48];
	snprintf(what, sizeof(what), "GetSystemMetrics(%d)", nIndex);
	BW1_UNIMPLEMENTED(what);
}

// The mode list mimics what a Windows desktop of the era offered; nothing is ever switched for real.
static std::vector<DisplayMode> ModeList()
{
	ReadDesktop();
	static const int sizes[][2] = {{640, 480},  {800, 600},   {1024, 768},  {1152, 864},
	                               {1280, 720}, {1280, 960},  {1280, 1024}, {1600, 1200}};
	std::vector<DisplayMode> modes;
	bool haveDesktop = false;
	for (const auto& size : sizes)
	{
		haveDesktop |= size[0] == g_desktop.width && size[1] == g_desktop.height;
		for (int bits : {16, 32})
			modes.push_back({size[0], size[1], bits, true});
	}
	if (!haveDesktop)
		for (int bits : {16, 32})
			modes.push_back({g_desktop.width, g_desktop.height, bits, true});
	return modes;
}

static void FillMode(DEVMODEA* dm, const DisplayMode& mode)
{
	dm->dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
	dm->dmBitsPerPel = mode.bitsPerPixel;
	dm->dmPelsWidth = mode.width;
	dm->dmPelsHeight = mode.height;
	dm->dmDisplayFrequency = 60;
}

BOOL WINAPI EnumDisplaySettingsA(LPCSTR lpszDeviceName, DWORD iModeNum, DEVMODEA* lpDevMode)
{
	if (lpszDeviceName)
		BW1_UNIMPLEMENTED("EnumDisplaySettingsA for a named device");
	if (iModeNum == ENUM_CURRENT_SETTINGS || iModeNum == ENUM_REGISTRY_SETTINGS)
	{
		ReadDesktop();
		DisplayMode mode;
		{
			std::lock_guard<std::mutex> guard(g_lock);
			mode = iModeNum == ENUM_CURRENT_SETTINGS ? g_mode : g_desktop;
		}
		FillMode(lpDevMode, mode);
		return TRUE;
	}
	std::vector<DisplayMode> modes = ModeList();
	if (iModeNum >= modes.size())
		return FALSE;
	FillMode(lpDevMode, modes[iModeNum]);
	return TRUE;
}

LONG WINAPI ChangeDisplaySettingsA(DEVMODEA* lpDevMode, DWORD dwFlags)
{
	ReadDesktop();
	// The display is never really switched: the mode is only recorded, GetSystemMetrics reports it, and
	// the game then sizes its window to it.
	DisplayMode mode = g_desktop;
	if (lpDevMode)
	{
		mode = g_mode;
		if ((lpDevMode->dmFields & DM_PELSWIDTH) && (lpDevMode->dmFields & DM_PELSHEIGHT))
		{
			if (lpDevMode->dmPelsWidth == 0 || lpDevMode->dmPelsHeight == 0)
				return DISP_CHANGE_BADMODE;
			mode.width = (int)lpDevMode->dmPelsWidth;
			mode.height = (int)lpDevMode->dmPelsHeight;
		}
		if (lpDevMode->dmFields & DM_BITSPERPEL)
			mode.bitsPerPixel = (int)lpDevMode->dmBitsPerPel;
	}
	if (!(dwFlags & CDS_TEST))
	{
		std::lock_guard<std::mutex> guard(g_lock);
		g_mode = mode;
	}
	return DISP_CHANGE_SUCCESSFUL;
}

// --- resources ------------------------------------------------------------------------------------------
// The executable's resources (icon, cursors, accelerators, bitmaps, dialogs) do not exist natively. The
// handles below are placeholders that the game only passes back to us.

HICON WINAPI LoadIconA(HINSTANCE hInstance, LPCSTR lpIconName)
{
	(void)hInstance;
	(void)lpIconName;
	return reinterpret_cast<HICON>(&g_iconObject);
}

HCURSOR WINAPI LoadCursorA(HINSTANCE hInstance, LPCSTR lpCursorName)
{
	(void)hInstance;
	(void)lpCursorName;
	return reinterpret_cast<HCURSOR>(&g_cursorObject);
}

HACCEL WINAPI LoadAcceleratorsA(HINSTANCE hInstance, LPCSTR lpTableName)
{
	(void)hInstance;
	(void)lpTableName;
	return reinterpret_cast<HACCEL>(&g_acceleratorObject);
}

HBITMAP WINAPI LoadBitmapA(HINSTANCE hInstance, LPCSTR lpBitmapName)
{
	(void)hInstance;
	(void)lpBitmapName;
	return nullptr; // no bitmap resources; the only caller is the assert dialog's priority icon
}

HANDLE WINAPI LoadImageA(HINSTANCE hInst, LPCSTR name, UINT type, int cx, int cy, UINT fuLoad)
{
	if (!(fuLoad & LR_LOADFROMFILE))
		return nullptr; // a resource of the executable
	if (type != IMAGE_BITMAP)
		BW1_UNIMPLEMENTED("LoadImageA of an icon or cursor file");
	if (cx || cy)
		BW1_UNIMPLEMENTED("LoadImageA with a requested size");
	(void)hInst;
	return LoadBitmapFile(name);
}

// --- message boxes ----------------------------------------------------------------------------------------

int WINAPI MessageBoxA(HWND hWnd, LPCSTR lpText, LPCSTR lpCaption, UINT uType)
{
	(void)hWnd;
	struct ButtonSpec
	{
		int id;
		const char* text;
	};
	static const ButtonSpec ok[] = {{IDOK, "OK"}};
	static const ButtonSpec okCancel[] = {{IDOK, "OK"}, {IDCANCEL, "Cancel"}};
	static const ButtonSpec abortRetryIgnore[] = {{IDABORT, "Abort"}, {IDRETRY, "Retry"}, {IDIGNORE, "Ignore"}};
	static const ButtonSpec yesNoCancel[] = {{IDYES, "Yes"}, {IDNO, "No"}, {IDCANCEL, "Cancel"}};
	static const ButtonSpec yesNo[] = {{IDYES, "Yes"}, {IDNO, "No"}};
	static const ButtonSpec retryCancel[] = {{IDRETRY, "Retry"}, {IDCANCEL, "Cancel"}};
	const ButtonSpec* specs;
	int count;
	switch (uType & MB_TYPEMASK)
	{
	case MB_OK:
		specs = ok, count = 1;
		break;
	case MB_OKCANCEL:
		specs = okCancel, count = 2;
		break;
	case MB_ABORTRETRYIGNORE:
		specs = abortRetryIgnore, count = 3;
		break;
	case MB_YESNOCANCEL:
		specs = yesNoCancel, count = 3;
		break;
	case MB_YESNO:
		specs = yesNo, count = 2;
		break;
	case MB_RETRYCANCEL:
		specs = retryCancel, count = 2;
		break;
	default:
		BW1_UNIMPLEMENTED("MessageBoxA button set");
	}
	int defaultIndex = std::min<int>((int)((uType & 0xF00) >> 8), count - 1);
	// Escape answers Cancel, else No, else the only button.
	int cancelIndex = count == 1 ? 0 : -1;
	for (int i = 0; i < count; ++i)
		if (specs[i].id == IDCANCEL || (specs[i].id == IDNO && cancelIndex < 0))
			cancelIndex = i;

	fprintf(stderr, "bw1: MessageBox \"%s\": %s\n", lpCaption ? lpCaption : "", lpText ? lpText : "");

	SDL_MessageBoxButtonData buttons[3] = {};
	for (int i = 0; i < count; ++i)
	{
		buttons[i].buttonID = specs[i].id;
		buttons[i].text = specs[i].text;
		if (i == defaultIndex)
			buttons[i].flags |= SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT;
		if (i == cancelIndex)
			buttons[i].flags |= SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT;
	}
	SDL_MessageBoxData data = {};
	switch (uType & MB_ICONMASK)
	{
	case MB_ICONHAND:
		data.flags = SDL_MESSAGEBOX_ERROR;
		break;
	case MB_ICONEXCLAMATION:
		data.flags = SDL_MESSAGEBOX_WARNING;
		break;
	default:
		data.flags = SDL_MESSAGEBOX_INFORMATION;
		break;
	}
	data.title = lpCaption ? lpCaption : "";
	data.message = lpText ? lpText : "";
	data.numbuttons = count;
	data.buttons = buttons;
	int pressed = specs[defaultIndex].id;
	if (!SDL_ShowMessageBox(&data, &pressed))
	{
		fprintf(stderr, "bw1: no message box could be shown (%s); answering with the default button\n", SDL_GetError());
		pressed = specs[defaultIndex].id;
	}
	return pressed;
}

// --- file dialogs ---------------------------------------------------------------------------------------

BOOL GetOpenFileNameA(LPOPENFILENAMEA ofn)
{
	(void)ofn;
	return FALSE; // cancelled; the only caller is a developer-only file picker
}

BOOL GetSaveFileNameA(LPOPENFILENAMEA ofn)
{
	(void)ofn;
	return FALSE;
}
} // extern "C"
