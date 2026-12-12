// IMM32 (input method manager) for the native port. There is no input method editor: every
// context is NULL, every query reports nothing, and every request is refused. The game's text
// input (LHLib TbIME) treats a NULL context as "no IME" and keeps working with plain key input.
#include <windows.h>

#include <imm.h>

BW1_EXTERN_C_BEGIN

HIMC WINAPI ImmGetContext(HWND hWnd)
{
	return NULL;
}

BOOL WINAPI ImmReleaseContext(HWND hWnd, HIMC hIMC)
{
	return FALSE;
}

HIMC WINAPI ImmCreateContext(void)
{
	return NULL;
}

BOOL WINAPI ImmDestroyContext(HIMC hIMC)
{
	return FALSE;
}

HIMC WINAPI ImmAssociateContext(HWND hWnd, HIMC hIMC)
{
	return NULL;
}

BOOL WINAPI ImmGetOpenStatus(HIMC hIMC)
{
	return FALSE;
}

BOOL WINAPI ImmSetOpenStatus(HIMC hIMC, BOOL fOpen)
{
	return FALSE;
}

BOOL WINAPI ImmSetCompositionWindow(HIMC hIMC, LPCOMPOSITIONFORM lpCompForm)
{
	return FALSE;
}

LONG WINAPI ImmGetCompositionStringA(HIMC hIMC, DWORD dwIndex, LPVOID lpBuf, DWORD dwBufLen)
{
	return 0;
}

BOOL WINAPI ImmSetCompositionStringA(HIMC hIMC, DWORD dwIndex, LPCVOID lpComp, DWORD dwCompLen, LPCVOID lpRead,
                                     DWORD dwReadLen)
{
	return FALSE;
}

DWORD WINAPI ImmGetCandidateListA(HIMC hIMC, DWORD deIndex, LPCANDIDATELIST lpCandList, DWORD dwBufLen)
{
	return 0;
}

BOOL WINAPI ImmNotifyIME(HIMC hIMC, DWORD dwAction, DWORD dwIndex, DWORD dwValue)
{
	return FALSE;
}

DWORD WINAPI ImmGetProperty(HKL hKL, DWORD fdwIndex)
{
	return 0;
}

UINT WINAPI ImmGetDescriptionA(HKL hKL, LPSTR lpszDescription, UINT uBufLen)
{
	if (lpszDescription != NULL && uBufLen > 0)
		lpszDescription[0] = '\0';
	return 0;
}

BW1_EXTERN_C_END
