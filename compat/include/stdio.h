/* MSVC-compatible <stdio.h>: the system header, but with a sprintf that rounds like MSVC's. */
#ifndef BW1_COMPAT_STDIO_H
#define BW1_COMPAT_STDIO_H

#include_next <stdio.h>
#include "bw1_crt.h"

#undef sprintf
#undef vsprintf
#define sprintf bw1_sprintf
#define vsprintf bw1_vsprintf

#endif /* BW1_COMPAT_STDIO_H */
