/* MSVC-compatible <wchar.h> for -fshort-wchar builds: the system header, then the 16-bit wide
 * string replacements. See bw1_wchar.h. */
#ifndef BW1_COMPAT_WCHAR_H
#define BW1_COMPAT_WCHAR_H

#include_next <wchar.h>
#include "bw1_wchar.h"

#endif /* BW1_COMPAT_WCHAR_H */
