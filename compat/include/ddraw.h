/* DirectDraw 7 header: wraps the decomp's ddraw.h (the DX7 SDK text, shipped upstream).
 *
 * The SDK header takes its COM path only under _WIN32, and it typedefs HRESULT/LONG itself
 * unless WIN32 is defined. Both macros are defined here just for the upstream include, so it
 * uses our COM base (objbase.h) and our base types, then they are removed again so the rest of
 * the translation unit sees a native (non-Windows) environment. */
#ifndef BW1_COMPAT_DDRAW_H
#define BW1_COMPAT_DDRAW_H

#include "windows.h" /* the SDK header expects windows.h first */
#include "objbase.h" /* pulls in <string.h> before the base GUID operators */
#include "wingdi_compat.h" /* PALETTEENTRY, RGNDATA */

/* HMONITOR comes from bw1_compat_base.h; the SDK would declare it a second time otherwise. */
#ifndef HMONITOR_DECLARED
#define HMONITOR_DECLARED
#endif

#ifndef _WIN32
#define _WIN32
#define BW1_DDRAW_OWNS_UNDERSCORE_WIN32
#endif
#ifndef WIN32
#define WIN32
#define BW1_DDRAW_OWNS_WIN32
#endif

#include_next <ddraw.h>

#ifdef BW1_DDRAW_OWNS_WIN32
#undef WIN32
#undef BW1_DDRAW_OWNS_WIN32
#endif
#ifdef BW1_DDRAW_OWNS_UNDERSCORE_WIN32
#undef _WIN32
#undef BW1_DDRAW_OWNS_UNDERSCORE_WIN32
#endif

#endif /* BW1_COMPAT_DDRAW_H */
