/* MSVC <process.h>: thread creation and process identity. */
#ifndef BW1_COMPAT_PROCESS_H
#define BW1_COMPAT_PROCESS_H

#include <stdint.h>

#include <string.h> /* bw1_compat_base.h uses memcmp */

#include "bw1_compat_base.h"

BW1_EXTERN_C_BEGIN

uintptr_t _beginthread(void (*start_address)(void*), unsigned int stack_size, void* arglist);
void _endthread(void);
uintptr_t _beginthreadex(void* security, unsigned int stack_size, unsigned int(__stdcall* start_address)(void*), void* arglist, unsigned int initflag, unsigned int* thrdaddr);
void _endthreadex(unsigned int retval);
int _getpid(void);

BW1_EXTERN_C_END

#endif /* BW1_COMPAT_PROCESS_H */
