/* MSVC-compatible <stdlib.h>: the system header plus the MSVC CRT extensions. */
#ifndef BW1_COMPAT_STDLIB_H
#define BW1_COMPAT_STDLIB_H

#include_next <stdlib.h>
#include "bw1_crt.h"

/* Path component limits, defined by MSVC's <stdlib.h>. */
#ifndef _MAX_PATH
#define _MAX_PATH 260
#define _MAX_DRIVE 3
#define _MAX_DIR 256
#define _MAX_FNAME 256
#define _MAX_EXT 256
#endif

#endif /* BW1_COMPAT_STDLIB_H */
