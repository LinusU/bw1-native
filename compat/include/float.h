/* MSVC <float.h>: the system header plus the MSVC floating-point control masks. */
#ifndef BW1_COMPAT_FLOAT_H
#define BW1_COMPAT_FLOAT_H

#include_next <float.h>

#define _EM_INVALID 0x00000010
#define _EM_DENORMAL 0x00080000
#define _EM_ZERODIVIDE 0x00000008
#define _EM_OVERFLOW 0x00000004
#define _EM_UNDERFLOW 0x00000002
#define _EM_INEXACT 0x00000001

#endif /* BW1_COMPAT_FLOAT_H */
