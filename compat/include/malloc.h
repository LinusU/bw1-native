/* MSVC <malloc.h>: heap extensions. */
#ifndef BW1_COMPAT_MALLOC_H
#define BW1_COMPAT_MALLOC_H

#include <alloca.h>
#include <stddef.h>
#include <stdlib.h>

#include "bw1_compat_base.h"

#define _alloca alloca

BW1_EXTERN_C_BEGIN

size_t _msize(void* memblock);

BW1_EXTERN_C_END

#endif /* BW1_COMPAT_MALLOC_H */
