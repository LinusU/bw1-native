/* Direct3D 7 types header: wraps the decomp's d3dtypes.h (the DX7 SDK text, shipped upstream).
 *
 * The upstream header includes "ddraw.h" with quotes, which would resolve to the raw upstream
 * ddraw.h when reached from the upstream directory. Including our ddraw.h wrapper first (and
 * the same _WIN32/WIN32 setup) keeps that from happening. See ddraw.h for the rationale. */
#ifndef BW1_COMPAT_D3DTYPES_H
#define BW1_COMPAT_D3DTYPES_H

#include "objbase.h" /* pulls in <string.h> before the base GUID operators */
#include "ddraw.h"

#ifndef _WIN32
#define _WIN32
#define BW1_D3DTYPES_OWNS_UNDERSCORE_WIN32
#endif
#ifndef WIN32
#define WIN32
#define BW1_D3DTYPES_OWNS_WIN32
#endif

#include_next <d3dtypes.h>

/* The game's 32-bit colours reach these in 64-bit longs, sign-extended if they were ints. */
#undef RGBA_GETALPHA
#define RGBA_GETALPHA(rgb) ((DWORD)(rgb) >> 24)

#ifdef BW1_D3DTYPES_OWNS_WIN32
#undef WIN32
#undef BW1_D3DTYPES_OWNS_WIN32
#endif
#ifdef BW1_D3DTYPES_OWNS_UNDERSCORE_WIN32
#undef _WIN32
#undef BW1_D3DTYPES_OWNS_UNDERSCORE_WIN32
#endif

#endif /* BW1_COMPAT_D3DTYPES_H */
