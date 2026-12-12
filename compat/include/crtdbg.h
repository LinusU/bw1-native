/* MSVC <crtdbg.h>: debug heap and reporting. Only the names the decomp uses are provided.
 * _CRTDBG_MAP_ALLOC has no effect: allocations go to the normal heap. */
#ifndef BW1_COMPAT_CRTDBG_H
#define BW1_COMPAT_CRTDBG_H

#include <assert.h>
#include <stdlib.h>

#include "bw1_compat_base.h"

#define _CRT_WARN 0
#define _CRT_ERROR 1
#define _CRT_ASSERT 2
#define _CRTDBG_MODE_FILE 0x1
#define _CRTDBG_MODE_DEBUG 0x4
#define _CRTDBG_ALLOC_MEM_DF 0x01
#define _CRTDBG_LEAK_CHECK_DF 0x20

#define _ASSERT(expr) assert(expr)
#define _ASSERTE(expr) assert(expr)

#endif /* BW1_COMPAT_CRTDBG_H */
