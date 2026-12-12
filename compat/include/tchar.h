/* MSVC <tchar.h>. TCHAR is char in this port, so the _t* names map to the narrow functions. */
#ifndef BW1_COMPAT_TCHAR_H
#define BW1_COMPAT_TCHAR_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bw1_compat_base.h"
#include "bw1_crt.h"

#define _tcslen strlen
#define _tcscpy strcpy
#define _tcsncpy strncpy
#define _tcscat strcat
#define _tcsncat strncat
#define _tcscmp strcmp
#define _tcsncmp strncmp
#define _tcsicmp _stricmp
#define _tcsnicmp _strnicmp
#define _tcschr strchr
#define _tcsrchr strrchr
#define _tcsstr strstr
#define _tcsdup _strdup
#define _tcslwr _strlwr
#define _tcsupr _strupr
#define _tprintf printf
#define _ftprintf fprintf
#define _stprintf sprintf
#define _sntprintf _snprintf
#define _vsntprintf _vsnprintf
#define _tcstol strtol
#define _tcstoul strtoul
#define _tcstod strtod
#define _tcsclen strlen
#define _tcsnlen strnlen

#endif /* BW1_COMPAT_TCHAR_H */
