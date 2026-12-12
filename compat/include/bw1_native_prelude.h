/* Forced into every decompiled translation unit (-include). Bridges MSVC 6 semantics the
 * sources rely on implicitly, without touching upstream files. */
#ifndef BW1_NATIVE_PRELUDE_H
#define BW1_NATIVE_PRELUDE_H

#ifdef __cplusplus
extern "C"
#else
extern
#endif
    __attribute__((noreturn)) void bw1_unimplemented(const char* function, const char* file, int line, const char* what);

/* For native code paths that are known to be missing: aborts with a diagnostic and backtrace. */
#define BW1_UNIMPLEMENTED(what) bw1_unimplemented(__func__, __FILE__, __LINE__, what)

#ifdef __cplusplus
#include <stddef.h>
#include <stdint.h>

/* MSVC 6 has no placement operator new[]: `new (file, line) T[n]` resolves to the debug
 * operator new that LHWin.h declares. Forward the array form to it. */
void* operator new(size_t size, const char* file_name, uint32_t line);
inline void* operator new[](size_t size, const char* file_name, uint32_t line)
{
	return operator new(size, file_name, line);
}
inline void operator delete(void* p, const char*, uint32_t) noexcept { ::operator delete(p); }
inline void operator delete[](void* p, const char*, uint32_t) noexcept { ::operator delete[](p); }
#endif

#endif /* BW1_NATIVE_PRELUDE_H */
