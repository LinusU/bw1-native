/* 16-bit wide-character CRT replacements.
 *
 * Decomp code is compiled with -fshort-wchar, so wchar_t is 16 bits wide (UTF-16 code units, as in
 * the game's own data). The macOS libc wide-character functions assume a 32-bit wchar_t and must
 * not be used on these strings. Each affected function is implemented under a distinct bw1_ name
 * (compat/src/crt_wchar.cpp) and the MSVC name is mapped to it below.
 *
 * This header is included from the wchar.h wrapper after the system <wchar.h> so that the system
 * declarations are not renamed. Include it through <wchar.h>, not directly. */
#ifndef BW1_WCHAR_H
#define BW1_WCHAR_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Same definitions as bw1_compat_base.h (see bw1_crt.h for why it is not included). */
#ifdef __cplusplus
#define BW1_EXTERN_C extern "C"
#define BW1_EXTERN_C_BEGIN extern "C" {
#define BW1_EXTERN_C_END }
#else
#define BW1_EXTERN_C extern
#define BW1_EXTERN_C_BEGIN
#define BW1_EXTERN_C_END
#endif

#if defined(__SIZEOF_WCHAR_T__) && __SIZEOF_WCHAR_T__ == 2

BW1_EXTERN_C_BEGIN

/* String length, copy, concatenation, comparison and search. */
size_t bw1_wcslen(const wchar_t* s);
wchar_t* bw1_wcscpy(wchar_t* dst, const wchar_t* src);
wchar_t* bw1_wcsncpy(wchar_t* dst, const wchar_t* src, size_t count);
wchar_t* bw1_wcscat(wchar_t* dst, const wchar_t* src);
wchar_t* bw1_wcsncat(wchar_t* dst, const wchar_t* src, size_t count);
int bw1_wcscmp(const wchar_t* a, const wchar_t* b);
int bw1_wcsncmp(const wchar_t* a, const wchar_t* b, size_t count);
wchar_t* bw1_wcschr(const wchar_t* s, wchar_t c);
wchar_t* bw1_wcsrchr(const wchar_t* s, wchar_t c);
wchar_t* bw1_wcsstr(const wchar_t* haystack, const wchar_t* needle);
wchar_t* bw1_wcspbrk(const wchar_t* s, const wchar_t* accept);
size_t bw1_wcsspn(const wchar_t* s, const wchar_t* accept);

/* MSVC extensions. Case folding covers ASCII and Latin-1 only (the C locale). */
int bw1__wcsicmp(const wchar_t* a, const wchar_t* b);
int bw1__wcsnicmp(const wchar_t* a, const wchar_t* b, size_t count);
wchar_t* bw1__wcsdup(const wchar_t* s);
wchar_t* bw1__wcslwr(wchar_t* s);
wchar_t* bw1__wcsupr(wchar_t* s);
int bw1__wtoi(const wchar_t* s);
int32_t bw1__wtol(const wchar_t* s);
wchar_t* bw1__itow(int value, wchar_t* buffer, int radix);

/* Character classes and case mapping, single code unit. */
wchar_t bw1_towlower(wchar_t c);
wchar_t bw1_towupper(wchar_t c);
int bw1_iswspace(wchar_t c);
int bw1_iswupper(wchar_t c);
int bw1_iswlower(wchar_t c);
int bw1_iswdigit(wchar_t c);
int bw1_iswalpha(wchar_t c);

/* Formatted output. MSVC 6 semantics: no count argument; %s in a wide format is a wide string,
 * %S is a narrow string. */
int bw1_swprintf(wchar_t* buffer, const wchar_t* format, ...);
int bw1_vswprintf(wchar_t* buffer, const wchar_t* format, va_list args);

BW1_EXTERN_C_END

/* Rename the MSVC names to the 16-bit implementations. Only the ones declared above.
 *
 * C++ only. The macOS SDK poisons the libc wide names in C (#pragma GCC poison), so a C translation
 * unit cannot define these macros and any use of the plain names is a compile error. C code calls
 * the bw1_ functions directly. No decomp C file uses wide strings. */
#ifdef __cplusplus
#define wcslen bw1_wcslen
#define wcscpy bw1_wcscpy
#define wcsncpy bw1_wcsncpy
#define wcscat bw1_wcscat
#define wcsncat bw1_wcsncat
#define wcscmp bw1_wcscmp
#define wcsncmp bw1_wcsncmp
#define wcschr bw1_wcschr
#define wcsrchr bw1_wcsrchr
#define wcsstr bw1_wcsstr
#define wcspbrk bw1_wcspbrk
#define wcsspn bw1_wcsspn
#define _wcsicmp bw1__wcsicmp
#define _wcsnicmp bw1__wcsnicmp
#define _wcsdup bw1__wcsdup
#define _wcslwr bw1__wcslwr
#define _wcsupr bw1__wcsupr
#define _wtoi bw1__wtoi
#define _wtol bw1__wtol
#define _itow bw1__itow
#define towlower bw1_towlower
#define towupper bw1_towupper
#define iswspace bw1_iswspace
#define iswupper bw1_iswupper
#define iswlower bw1_iswlower
#define iswdigit bw1_iswdigit
#define iswalpha bw1_iswalpha
#define swprintf bw1_swprintf
#define vswprintf bw1_vswprintf

/* Decomp sources use char16_t* for the same 16-bit text. The types differ in C++, so forward the
 * common string functions to the wchar_t versions. Both are UTF-16 code units. */
inline size_t bw1_wcslen(const char16_t* s) { return bw1_wcslen(reinterpret_cast<const wchar_t*>(s)); }
inline char16_t* bw1_wcscpy(char16_t* d, const char16_t* s) { return reinterpret_cast<char16_t*>(bw1_wcscpy(reinterpret_cast<wchar_t*>(d), reinterpret_cast<const wchar_t*>(s))); }
inline char16_t* bw1_wcsncpy(char16_t* d, const char16_t* s, size_t n) { return reinterpret_cast<char16_t*>(bw1_wcsncpy(reinterpret_cast<wchar_t*>(d), reinterpret_cast<const wchar_t*>(s), n)); }
inline char16_t* bw1_wcscat(char16_t* d, const char16_t* s) { return reinterpret_cast<char16_t*>(bw1_wcscat(reinterpret_cast<wchar_t*>(d), reinterpret_cast<const wchar_t*>(s))); }
inline char16_t* bw1_wcsncat(char16_t* d, const char16_t* s, size_t n) { return reinterpret_cast<char16_t*>(bw1_wcsncat(reinterpret_cast<wchar_t*>(d), reinterpret_cast<const wchar_t*>(s), n)); }
inline int bw1_wcscmp(const char16_t* a, const char16_t* b) { return bw1_wcscmp(reinterpret_cast<const wchar_t*>(a), reinterpret_cast<const wchar_t*>(b)); }
inline int bw1_wcsncmp(const char16_t* a, const char16_t* b, size_t n) { return bw1_wcsncmp(reinterpret_cast<const wchar_t*>(a), reinterpret_cast<const wchar_t*>(b), n); }
#endif /* __cplusplus */

#endif /* __SIZEOF_WCHAR_T__ == 2 */

/* wsprintf family (narrow, so independent of wchar_t width). Output is limited to 1024 characters,
 * as in MSVC. */
BW1_EXTERN_C int bw1_wsprintfA(char* buffer, const char* format, ...);
#define wsprintfA bw1_wsprintfA
#define wsprintf bw1_wsprintfA

#endif /* BW1_WCHAR_H */
