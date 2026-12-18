/* Shell functions (shell32). */
#ifndef BW1_COMPAT_SHELLAPI_H
#define BW1_COMPAT_SHELLAPI_H

#include "bw1_compat_base.h"

#ifndef SE_ERR_NOASSOC
#define SE_ERR_FNF 2
#define SE_ERR_NOASSOC 31
#endif

/* Opens a URL or document in the user's default application. Succeeded when the result is above 32. */
BW1_EXTERN_C HINSTANCE WINAPI ShellExecuteA(HWND hwnd, LPCSTR lpOperation, LPCSTR lpFile, LPCSTR lpParameters,
                                            LPCSTR lpDirectory, INT nShowCmd);

#endif
