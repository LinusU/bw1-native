/* MSVC-compatible <stdlib.h>: the system header plus the MSVC CRT extensions. */
#ifndef BW1_COMPAT_STDLIB_H
#define BW1_COMPAT_STDLIB_H

#include_next <stdlib.h>
#include "bw1_crt.h"

/* CMakeLists.txt replaces rand and srand in game units by MSVC's (compat/src/crt.cpp). */
#undef RAND_MAX
#define RAND_MAX 0x7fff

/* Path component limits, defined by MSVC's <stdlib.h>. */
#ifndef _MAX_PATH
#define _MAX_PATH 260
#define _MAX_DRIVE 3
#define _MAX_DIR 256
#define _MAX_FNAME 256
#define _MAX_EXT 256
#endif

#ifndef MAX_PATH
#define MAX_PATH 260
#endif

/* MSVC's <stdlib.h> defines these as macros that the CRT itself uses. */
#ifdef __cplusplus
/* MSVC's long is 32 bits, so abs(long) is an int-width call. Without this overload, long arguments
 * are ambiguous between the int, float and double overloads on this target. */
inline long abs(long value) { return value < 0 ? -value : value; }
#endif

#ifndef __min
#define __min(a, b) (((a) < (b)) ? (a) : (b))
#define __max(a, b) (((a) > (b)) ? (a) : (b))
#endif

#endif /* BW1_COMPAT_STDLIB_H */
