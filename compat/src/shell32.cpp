// Shell functions (shell32) for the native port.
#include <windows.h>

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_misc.h>

#include <cstdint>
#include <cstring>

HINSTANCE WINAPI ShellExecuteA(HWND, LPCSTR lpOperation, LPCSTR lpFile, LPCSTR lpParameters, LPCSTR, INT)
{
	if (lpFile == NULL)
		return reinterpret_cast<HINSTANCE>(static_cast<intptr_t>(SE_ERR_FNF));
	// The game only opens web pages. Anything else would need a path translation first.
	const bool isWebPage = strncmp(lpFile, "http://", 7) == 0 || strncmp(lpFile, "https://", 8) == 0;
	const bool isOpen = lpOperation == NULL || strcmp(lpOperation, "open") == 0;
	if (!isWebPage || !isOpen || lpParameters != NULL || !SDL_OpenURL(lpFile))
	{
		SDL_Log("ShellExecuteA: cannot open %s", lpFile);
		return reinterpret_cast<HINSTANCE>(static_cast<intptr_t>(SE_ERR_NOASSOC));
	}
	return reinterpret_cast<HINSTANCE>(static_cast<intptr_t>(33));
}
