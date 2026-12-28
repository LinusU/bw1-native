/* 16-bit wide-character CRT implementations for -fshort-wchar builds. See bw1_wchar.h for why these
 * exist instead of the libc versions. Declarations come from <wchar.h> (the compat wrapper), which
 * also renames the MSVC names onto the bw1_ functions defined here. */

#include <wchar.h>

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <vector>
#include <string>

#include "bw1_wchar.h"
#include "printf_rounding.h"

#if defined(__SIZEOF_WCHAR_T__) && __SIZEOF_WCHAR_T__ == 2

#pragma clang diagnostic ignored "-Wformat-nonliteral"
#pragma clang diagnostic ignored "-Wformat-security"

namespace
{

/* Case mapping and classes for the C locale: ASCII plus Latin-1. */
inline wchar_t fold_lower(wchar_t c)
{
	if ((c >= L'A' && c <= L'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7))
	{
		return static_cast<wchar_t>(c + 32);
	}
	return c;
}

inline wchar_t fold_upper(wchar_t c)
{
	if ((c >= L'a' && c <= L'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7))
	{
		return static_cast<wchar_t>(c - 32);
	}
	return c;
}

inline bool is_digit(wchar_t c)
{
	return c >= L'0' && c <= L'9';
}

/* Output sink for the formatter. The MSVC 6 wide formatters have no count, so this is unbounded. */
struct WideOut
{
	wchar_t* buf;
	size_t pos;

	void put(wchar_t c)
	{
		buf[pos++] = c;
	}

	void put_narrow(const char* s, size_t n)
	{
		for (size_t i = 0; i < n; ++i)
		{
			put(static_cast<wchar_t>(static_cast<unsigned char>(s[i])));
		}
	}
};

enum SizeMod
{
	SZ_NONE,
	SZ_CHAR,
	SZ_SHORT,
	SZ_LONG,
	SZ_LONGLONG,
	SZ_SIZE,
};

struct Spec
{
	bool left = false;
	bool plus = false;
	bool space = false;
	bool zero = false;
	bool alt = false;
	int width = 0;
	bool has_prec = false;
	int prec = 0;
	SizeMod size = SZ_NONE;
};

/* Builds the narrow printf conversion equivalent to the spec. */
std::string narrow_spec(const Spec& s, char conv, bool long_long)
{
	std::string f = "%";
	if (s.left) f += '-';
	if (s.plus) f += '+';
	if (s.space) f += ' ';
	if (s.zero) f += '0';
	if (s.alt) f += '#';
	if (s.width > 0) f += std::to_string(s.width);
	if (s.has_prec)
	{
		f += '.';
		f += std::to_string(s.prec);
	}
	if (long_long) f += "ll";
	f += conv;
	return f;
}

template<typename T>
std::string render(const std::string& fmt, T value)
{
	int n = snprintf(nullptr, 0, fmt.c_str(), value);
	if (n <= 0)
	{
		return std::string();
	}
	std::vector<char> buf(static_cast<size_t>(n) + 1);
	snprintf(buf.data(), buf.size(), fmt.c_str(), value);
	return std::string(buf.data(), static_cast<size_t>(n));
}

/* Pads and writes a string of wide characters, honouring width and precision. */
void emit_wide_string(WideOut& out, const Spec& s, const wchar_t* str, size_t len)
{
	size_t count = s.has_prec && static_cast<size_t>(s.prec) < len ? static_cast<size_t>(s.prec) : len;
	size_t pad = static_cast<size_t>(s.width) > count ? static_cast<size_t>(s.width) - count : 0;
	if (!s.left)
	{
		for (size_t i = 0; i < pad; ++i) out.put(L' ');
	}
	for (size_t i = 0; i < count; ++i) out.put(str[i]);
	if (s.left)
	{
		for (size_t i = 0; i < pad; ++i) out.put(L' ');
	}
}

void emit_narrow_string(WideOut& out, const Spec& s, const char* str, size_t len)
{
	size_t count = s.has_prec && static_cast<size_t>(s.prec) < len ? static_cast<size_t>(s.prec) : len;
	size_t pad = static_cast<size_t>(s.width) > count ? static_cast<size_t>(s.width) - count : 0;
	if (!s.left)
	{
		for (size_t i = 0; i < pad; ++i) out.put(L' ');
	}
	out.put_narrow(str, count);
	if (s.left)
	{
		for (size_t i = 0; i < pad; ++i) out.put(L' ');
	}
}

void format_wide(WideOut& out, const wchar_t* f, va_list ap)
{
	while (*f != L'\0')
	{
		if (*f != L'%')
		{
			out.put(*f++);
			continue;
		}
		++f;
		if (*f == L'%')
		{
			out.put(L'%');
			++f;
			continue;
		}

		Spec s;
		for (;; ++f)
		{
			bool handled = true;
			switch (*f)
			{
				case L'-': s.left = true; break;
				case L'+': s.plus = true; break;
				case L' ': s.space = true; break;
				case L'0': s.zero = true; break;
				case L'#': s.alt = true; break;
				default: handled = false; break;
			}
			if (!handled)
			{
				break;
			}
		}

		if (*f == L'*')
		{
			int w = va_arg(ap, int);
			if (w < 0)
			{
				s.left = true;
				w = -w;
			}
			s.width = w;
			++f;
		}
		else
		{
			while (is_digit(*f))
			{
				s.width = s.width * 10 + (*f++ - L'0');
			}
		}

		if (*f == L'.')
		{
			++f;
			s.has_prec = true;
			if (*f == L'*')
			{
				int p = va_arg(ap, int);
				s.has_prec = p >= 0;
				s.prec = p >= 0 ? p : 0;
				++f;
			}
			else
			{
				while (is_digit(*f))
				{
					s.prec = s.prec * 10 + (*f++ - L'0');
				}
			}
		}

		switch (*f)
		{
			case L'h':
				++f;
				if (*f == L'h')
				{
					++f;
					s.size = SZ_CHAR;
				}
				else
				{
					s.size = SZ_SHORT;
				}
				break;
			case L'l':
				++f;
				if (*f == L'l')
				{
					++f;
					s.size = SZ_LONGLONG;
				}
				else
				{
					s.size = SZ_LONG;
				}
				break;
			case L'L':
			case L'q':
			case L'j':
				++f;
				s.size = SZ_LONGLONG;
				break;
			case L'z':
			case L't':
				++f;
				s.size = SZ_SIZE;
				break;
			case L'I':
				++f;
				if (f[0] == L'6' && f[1] == L'4')
				{
					f += 2;
					s.size = SZ_LONGLONG;
				}
				else if (f[0] == L'3' && f[1] == L'2')
				{
					f += 2;
					s.size = SZ_LONG;
				}
				else
				{
					s.size = SZ_SIZE;
				}
				break;
			case L'w':
				++f;
				break;
			default:
				break;
		}

		wchar_t conv = *f;
		if (conv == L'\0')
		{
			break;
		}
		++f;

		switch (conv)
		{
			case L'd':
			case L'i':
			{
				long long v;
				switch (s.size)
				{
					case SZ_LONGLONG: v = va_arg(ap, long long); break;
					case SZ_SIZE: v = static_cast<long long>(va_arg(ap, intptr_t)); break;
					case SZ_SHORT: v = static_cast<short>(va_arg(ap, int)); break;
					case SZ_CHAR: v = static_cast<signed char>(va_arg(ap, int)); break;
					default: v = va_arg(ap, int); break; /* MSVC long and int are 32 bits */
				}
				std::string text = render(narrow_spec(s, 'd', true), v);
				out.put_narrow(text.data(), text.size());
				break;
			}
			case L'u':
			case L'x':
			case L'X':
			case L'o':
			{
				unsigned long long v;
				switch (s.size)
				{
					case SZ_LONGLONG: v = va_arg(ap, unsigned long long); break;
					case SZ_SIZE: v = static_cast<unsigned long long>(va_arg(ap, size_t)); break;
					case SZ_SHORT: v = static_cast<unsigned short>(va_arg(ap, int)); break;
					case SZ_CHAR: v = static_cast<unsigned char>(va_arg(ap, int)); break;
					default: v = va_arg(ap, unsigned int); break;
				}
				std::string text = render(narrow_spec(s, static_cast<char>(conv), true), v);
				out.put_narrow(text.data(), text.size());
				break;
			}
			case L'p':
			{
				void* p = va_arg(ap, void*);
				std::string text = render(narrow_spec(s, 'p', false), p);
				out.put_narrow(text.data(), text.size());
				break;
			}
			case L'e':
			case L'E':
			case L'f':
			case L'F':
			case L'g':
			case L'G':
			case L'a':
			case L'A':
			{
				double v = va_arg(ap, double);
				if (conv == L'f')
				{
					v = bw1::RoundedLikeMsvc(v, s.has_prec ? s.prec : 6);
				}
				std::string text = render(narrow_spec(s, static_cast<char>(conv), false), v);
				out.put_narrow(text.data(), text.size());
				break;
			}
			case L'c':
			{
				if (s.size == SZ_SHORT || s.size == SZ_CHAR)
				{
					char c = static_cast<char>(va_arg(ap, int));
					emit_narrow_string(out, s, &c, 1);
				}
				else
				{
					wchar_t c = static_cast<wchar_t>(va_arg(ap, int));
					emit_wide_string(out, s, &c, 1);
				}
				break;
			}
			case L's':
			case L'S':
			{
				/* MSVC wide formats: %s is a wide string, %S (and %hs) a narrow one. */
				bool narrow = conv == L'S' || s.size == SZ_SHORT || s.size == SZ_CHAR;
				if (narrow)
				{
					const char* str = va_arg(ap, const char*);
					if (str == nullptr) str = "(null)";
					emit_narrow_string(out, s, str, strlen(str));
				}
				else
				{
					const wchar_t* str = va_arg(ap, const wchar_t*);
					if (str == nullptr)
					{
						static const wchar_t kNull[] = {L'(', L'n', L'u', L'l', L'l', L')', 0};
						str = kNull;
					}
					emit_wide_string(out, s, str, bw1_wcslen(str));
				}
				break;
			}
			case L'n':
			{
				int* count = va_arg(ap, int*);
				if (count != nullptr)
				{
					*count = static_cast<int>(out.pos);
				}
				break;
			}
			default:
				/* Unknown conversion: copy it through so the problem is visible in the output. */
				out.put(L'%');
				out.put(conv);
				break;
		}
	}
}

} // namespace

/* ---------------------------------------------------------------------------------------------
 * Strings
 * ------------------------------------------------------------------------------------------- */

extern "C" size_t bw1_wcslen(const wchar_t* s)
{
	const wchar_t* p = s;
	while (*p != L'\0') ++p;
	return static_cast<size_t>(p - s);
}

extern "C" wchar_t* bw1_wcscpy(wchar_t* dst, const wchar_t* src)
{
	wchar_t* d = dst;
	while ((*d++ = *src++) != L'\0')
	{
	}
	return dst;
}

extern "C" wchar_t* bw1_wcsncpy(wchar_t* dst, const wchar_t* src, size_t count)
{
	size_t i = 0;
	for (; i < count && src[i] != L'\0'; ++i)
	{
		dst[i] = src[i];
	}
	for (; i < count; ++i)
	{
		dst[i] = L'\0';
	}
	return dst;
}

extern "C" wchar_t* bw1_wcscat(wchar_t* dst, const wchar_t* src)
{
	bw1_wcscpy(dst + bw1_wcslen(dst), src);
	return dst;
}

extern "C" wchar_t* bw1_wcsncat(wchar_t* dst, const wchar_t* src, size_t count)
{
	wchar_t* d = dst + bw1_wcslen(dst);
	size_t i = 0;
	for (; i < count && src[i] != L'\0'; ++i)
	{
		d[i] = src[i];
	}
	d[i] = L'\0';
	return dst;
}

extern "C" int bw1_wcscmp(const wchar_t* a, const wchar_t* b)
{
	while (*a != L'\0' && *a == *b)
	{
		++a;
		++b;
	}
	return *a < *b ? -1 : (*a > *b ? 1 : 0);
}

extern "C" int bw1_wcsncmp(const wchar_t* a, const wchar_t* b, size_t count)
{
	for (size_t i = 0; i < count; ++i, ++a, ++b)
	{
		if (*a != *b)
		{
			return *a < *b ? -1 : 1;
		}
		if (*a == L'\0')
		{
			return 0;
		}
	}
	return 0;
}

extern "C" wchar_t* bw1_wcschr(const wchar_t* s, wchar_t c)
{
	for (;; ++s)
	{
		if (*s == c)
		{
			return const_cast<wchar_t*>(s);
		}
		if (*s == L'\0')
		{
			return nullptr;
		}
	}
}

extern "C" wchar_t* bw1_wcsrchr(const wchar_t* s, wchar_t c)
{
	const wchar_t* last = nullptr;
	for (;; ++s)
	{
		if (*s == c)
		{
			last = s;
		}
		if (*s == L'\0')
		{
			return const_cast<wchar_t*>(last);
		}
	}
}

extern "C" wchar_t* bw1_wcsstr(const wchar_t* haystack, const wchar_t* needle)
{
	if (*needle == L'\0')
	{
		return const_cast<wchar_t*>(haystack);
	}
	for (; *haystack != L'\0'; ++haystack)
	{
		const wchar_t* h = haystack;
		const wchar_t* n = needle;
		while (*n != L'\0' && *h == *n)
		{
			++h;
			++n;
		}
		if (*n == L'\0')
		{
			return const_cast<wchar_t*>(haystack);
		}
	}
	return nullptr;
}

extern "C" wchar_t* bw1_wcspbrk(const wchar_t* s, const wchar_t* accept)
{
	for (; *s != L'\0'; ++s)
	{
		for (const wchar_t* a = accept; *a != L'\0'; ++a)
		{
			if (*s == *a)
			{
				return const_cast<wchar_t*>(s);
			}
		}
	}
	return nullptr;
}

extern "C" size_t bw1_wcsspn(const wchar_t* s, const wchar_t* accept)
{
	size_t n = 0;
	for (; s[n] != L'\0'; ++n)
	{
		bool found = false;
		for (const wchar_t* a = accept; *a != L'\0' && !found; ++a)
		{
			found = s[n] == *a;
		}
		if (!found)
		{
			break;
		}
	}
	return n;
}

extern "C" int bw1__wcsicmp(const wchar_t* a, const wchar_t* b)
{
	for (;; ++a, ++b)
	{
		wchar_t ca = fold_lower(*a);
		wchar_t cb = fold_lower(*b);
		if (ca != cb)
		{
			return ca < cb ? -1 : 1;
		}
		if (ca == L'\0')
		{
			return 0;
		}
	}
}

extern "C" int bw1__wcsnicmp(const wchar_t* a, const wchar_t* b, size_t count)
{
	for (size_t i = 0; i < count; ++i, ++a, ++b)
	{
		wchar_t ca = fold_lower(*a);
		wchar_t cb = fold_lower(*b);
		if (ca != cb)
		{
			return ca < cb ? -1 : 1;
		}
		if (ca == L'\0')
		{
			return 0;
		}
	}
	return 0;
}

extern "C" wchar_t* bw1__wcsdup(const wchar_t* s)
{
	if (s == nullptr)
	{
		return nullptr;
	}
	size_t n = bw1_wcslen(s) + 1;
	wchar_t* copy = static_cast<wchar_t*>(malloc(n * sizeof(wchar_t)));
	if (copy != nullptr)
	{
		memcpy(copy, s, n * sizeof(wchar_t));
	}
	return copy;
}

extern "C" wchar_t* bw1__wcslwr(wchar_t* s)
{
	for (wchar_t* p = s; *p != L'\0'; ++p)
	{
		*p = fold_lower(*p);
	}
	return s;
}

extern "C" wchar_t* bw1__wcsupr(wchar_t* s)
{
	for (wchar_t* p = s; *p != L'\0'; ++p)
	{
		*p = fold_upper(*p);
	}
	return s;
}

extern "C" int32_t bw1__wtol(const wchar_t* s)
{
	while (*s == L' ' || (*s >= 0x09 && *s <= 0x0D))
	{
		++s;
	}
	bool negative = false;
	if (*s == L'-' || *s == L'+')
	{
		negative = *s == L'-';
		++s;
	}
	int64_t value = 0;
	while (is_digit(*s))
	{
		value = value * 10 + (*s++ - L'0');
		if (value > 0x7FFFFFFFFFFFLL)
		{
			break; /* overflow is undefined in the MSVC implementation; stop accumulating */
		}
	}
	return static_cast<int32_t>(negative ? -value : value);
}

extern "C" int bw1__wtoi(const wchar_t* s)
{
	return static_cast<int>(bw1__wtol(s));
}

extern "C" wchar_t* bw1__itow(int value, wchar_t* buffer, int radix)
{
	if (radix < 2 || radix > 36)
	{
		errno = EINVAL;
		return nullptr;
	}
	bool negative = value < 0 && radix == 10;
	uint64_t magnitude = negative ? static_cast<uint64_t>(-static_cast<int64_t>(value))
	                              : static_cast<uint64_t>(static_cast<uint32_t>(value));

	wchar_t scratch[40];
	size_t n = 0;
	do
	{
		unsigned digit = static_cast<unsigned>(magnitude % static_cast<unsigned>(radix));
		scratch[n++] = static_cast<wchar_t>(digit < 10 ? L'0' + digit : L'a' + (digit - 10));
		magnitude /= static_cast<unsigned>(radix);
	} while (magnitude != 0);

	size_t pos = 0;
	if (negative)
	{
		buffer[pos++] = L'-';
	}
	while (n > 0)
	{
		buffer[pos++] = scratch[--n];
	}
	buffer[pos] = L'\0';
	return buffer;
}

/* ---------------------------------------------------------------------------------------------
 * Character classes
 * ------------------------------------------------------------------------------------------- */

extern "C" wchar_t bw1_towlower(wchar_t c)
{
	return fold_lower(c);
}

extern "C" wchar_t bw1_towupper(wchar_t c)
{
	return fold_upper(c);
}

extern "C" int bw1_iswspace(wchar_t c)
{
	return c == L' ' || (c >= 0x09 && c <= 0x0D) ? 1 : 0;
}

extern "C" int bw1_iswupper(wchar_t c)
{
	return (c >= L'A' && c <= L'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7) ? 1 : 0;
}

extern "C" int bw1_iswlower(wchar_t c)
{
	return (c >= L'a' && c <= L'z') || (c >= 0xDF && c <= 0xFF && c != 0xF7) ? 1 : 0;
}

extern "C" int bw1_iswdigit(wchar_t c)
{
	return is_digit(c) ? 1 : 0;
}

extern "C" int bw1_iswalpha(wchar_t c)
{
	return bw1_iswupper(c) || bw1_iswlower(c) ? 1 : 0;
}

/* ---------------------------------------------------------------------------------------------
 * Formatted output
 * ------------------------------------------------------------------------------------------- */

extern "C" int bw1_vswprintf(wchar_t* buffer, const wchar_t* format, va_list args)
{
	WideOut out{buffer, 0};
	format_wide(out, format, args);
	buffer[out.pos] = L'\0';
	return static_cast<int>(out.pos);
}

extern "C" int bw1_swprintf(wchar_t* buffer, const wchar_t* format, ...)
{
	va_list args;
	va_start(args, format);
	int n = bw1_vswprintf(buffer, format, args);
	va_end(args);
	return n;
}

extern "C" int bw1_wsprintfA(char* buffer, const char* format, ...)
{
	/* MSVC wsprintf stops at 1024 characters including the terminator. */
	va_list args;
	va_start(args, format);
	int n = vsnprintf(buffer, 1024, format, args);
	va_end(args);
	if (n > 1023)
	{
		n = 1023;
	}
	return n;
}

#endif /* __SIZEOF_WCHAR_T__ == 2 */
