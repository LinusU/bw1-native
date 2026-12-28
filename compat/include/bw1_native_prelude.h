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

/* Before a function whose floating point the original computed with 53 bits, because it runs before
 * there is a Direct3D device (see tools/x87_single.py). BW1_X87_DOUBLE_EXPRESSIONS goes first in its body
 * and gives float expressions the same precision. */
#define BW1_X87_DOUBLE_PRECISION __attribute__((annotate("x87 double precision")))
#define BW1_X87_DOUBLE_EXPRESSIONS _Pragma("clang fp eval_method(double)")

#ifdef __cplusplus
#include <stddef.h>
#include <stdint.h>

/* __declspec(dllexport) must already map to default visibility in headers that are included before
 * windows.h; otherwise the hidden-visibility DLL modules export nothing from them. */
#include "bw1_compat_base.h"

/* MSVC 6 has no placement operator new[]: `new (file, line) T[n]` resolves to the debug
 * operator new that LHWin.h declares. Forward the array form to it. */
void* operator new(size_t size, const char* file_name, uint32_t line);
inline void* operator new[](size_t size, const char* file_name, uint32_t line)
{
	return operator new(size, file_name, line);
}
inline void operator delete(void* p, const char*, uint32_t) noexcept { ::operator delete(p); }
inline void operator delete[](void* p, const char*, uint32_t) noexcept { ::operator delete[](p); }

/* The decomp's MSVC shim (include/uchar.h) makes char16_t a typedef of wchar_t, and the sources mix
 * the two freely. Natively char16_t is a distinct type, so it is mapped onto wchar_t (16-bit under
 * -fshort-wchar). The standard library is included first so its own char16_t uses are untouched. */
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <deque>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <limits>
#include <list>
#include <map>
#include <memory>
#include <new>
#include <queue>
#include <set>
#include <sstream>
#include <stack>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#define char16_t wchar_t

/* The library's own wide strings count and compare with the C library's functions, which take wchar_t
 * for 32 bits, and so they lose half of a text. */
struct bw1_wide_traits : std::char_traits<wchar_t>
{
	static size_t length(const wchar_t* text)
	{
		size_t count = 0;
		while (text[count] != 0)
		{
			++count;
		}
		return count;
	}
	static int compare(const wchar_t* a, const wchar_t* b, size_t count)
	{
		for (; count != 0; --count, ++a, ++b)
		{
			if (*a != *b)
			{
				return *a < *b ? -1 : 1;
			}
		}
		return 0;
	}
	static const wchar_t* find(const wchar_t* text, size_t count, const wchar_t& c)
	{
		for (; count != 0; --count, ++text)
		{
			if (*text == c)
			{
				return text;
			}
		}
		return NULL;
	}
};
namespace std
{
typedef basic_string<wchar_t, bw1_wide_traits> bw1_wstring;
} // namespace std
#define wstring bw1_wstring

/* MSVC 6's <algorithm> implements std::min/max as std::_cpp_min/_cpp_max. */
namespace std
{
template<class T> inline const T& _cpp_min(const T& a, const T& b) { return b < a ? b : a; }
template<class T> inline const T& _cpp_max(const T& a, const T& b) { return a < b ? b : a; }
} // namespace std

/* windef.h's min and max are macros, which evaluate the argument they return twice. The game passes
 * calls that draw random numbers, so evaluating them once would change every number drawn later. The
 * standard library headers above are safe because they are already included. */
#ifndef NOMINMAX
#define max(a, b) (((a) > (b)) ? (a) : (b))
#define min(a, b) (((a) < (b)) ? (a) : (b))
#endif

/* MSVC 6 accepts `DECLARE_LH_LIST_HEAD(EarthQuake);` with nothing defining it, as an implicit-int
 * function declaration that nothing uses. */
#define DECLARE_LH_LIST_HEAD(type)
#endif

#endif /* BW1_NATIVE_PRELUDE_H */
