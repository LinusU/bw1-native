/* MSVC CRT extensions that are not part of the C standard library on macOS.
 * Included from the stdio.h, string.h, stdlib.h, io.h, direct.h, process.h, malloc.h and tchar.h wrappers.
 * Names follow the MSVC CRT spelling; implementations live in compat/src/crt.cpp. */
#ifndef BW1_CRT_H
#define BW1_CRT_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Same definitions as bw1_compat_base.h. That header is not included here: its C++ templates
 * must not end up inside the extern "C" blocks some callers wrap around <stdlib.h>. */
#ifdef __cplusplus
#define BW1_EXTERN_C extern "C"
#define BW1_EXTERN_C_BEGIN extern "C" {
#define BW1_EXTERN_C_END }
#else
#define BW1_EXTERN_C extern
#define BW1_EXTERN_C_BEGIN
#define BW1_EXTERN_C_END
#endif

BW1_EXTERN_C_BEGIN

/* ---- <io.h> ---- */
int _unlink(const char* path);

/* ---- <string.h> ---- */
int _stricmp(const char* a, const char* b);
int _strcmpi(const char* a, const char* b);
int stricmp(const char* a, const char* b);
int strnicmp(const char* a, const char* b, size_t count);
int _strnicmp(const char* a, const char* b, size_t count);
int _memicmp(const void* a, const void* b, size_t count);
char* _strdup(const char* s);
char* _strlwr(char* s);
char* _strupr(char* s);
char* _strrev(char* s);

/* ---- <stdlib.h> ---- */
char* _itoa(int value, char* buffer, int radix);
char* _ltoa(int32_t value, char* buffer, int radix);
char* _ultoa(uint32_t value, char* buffer, int radix);
char* _i64toa(int64_t value, char* buffer, int radix);
char* _ui64toa(uint64_t value, char* buffer, int radix);
void _splitpath(const char* path, char* drive, char* dir, char* fname, char* ext);
void _makepath(char* path, const char* drive, const char* dir, const char* fname, const char* ext);

/* ---- <stdio.h> ---- */
int bw1_sprintf(char* buffer, const char* format, ...) __attribute__((format(printf, 2, 3)));
int bw1_vsprintf(char* buffer, const char* format, va_list args) __attribute__((format(printf, 2, 0)));
int _snprintf(char* buffer, size_t count, const char* format, ...);
int _vsnprintf(char* buffer, size_t count, const char* format, va_list args);

/* ---- <io.h> / <direct.h> style access checks ---- */
int _access(const char* path, int mode);

/* ---- <float.h> / <math.h> ---- */
int _finite(double x);
int _isnan(double x);
int _isinf(double x);
unsigned int _controlfp(unsigned int newValue, unsigned int mask);

/* ---- <time.h> ---- */
void _tzset(void);

/* ---- <stdlib.h> environment ---- */
int _putenv(const char* envstring);

BW1_EXTERN_C_END

#endif /* BW1_CRT_H */
