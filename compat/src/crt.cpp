/* MSVC CRT extensions (narrow strings, numeric conversion, file descriptors, directories,
 * threads). Declared in compat/include/bw1_crt.h, io.h, direct.h, process.h and malloc.h.
 * Wide-character functions are in crt_wchar.cpp. */

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <algorithm>
#include <new>
#include <malloc/malloc.h>
#include <string>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "bw1_crt.h"
#include "direct.h"
#include "io.h"
#include "kernel_object.h"
#include "malloc.h"
#include "platform.h"
#include "printf_rounding.h"
#include "process.h"

namespace
{

inline int ascii_lower(int c)
{
	return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

inline int ascii_upper(int c)
{
	return (c >= 'a' && c <= 'z') ? c - ('a' - 'A') : c;
}

inline bool is_separator(char c)
{
	return c == '\\' || c == '/';
}

/* Writes value in the given radix. Returns false if radix is outside 2..36. */
bool format_radix(uint64_t value, bool negative, char* buffer, int radix)
{
	if (radix < 2 || radix > 36)
	{
		return false;
	}

	char scratch[70];
	size_t n = 0;
	do
	{
		unsigned digit = static_cast<unsigned>(value % static_cast<unsigned>(radix));
		scratch[n++] = static_cast<char>(digit < 10 ? '0' + digit : 'a' + (digit - 10));
		value /= static_cast<unsigned>(radix);
	} while (value != 0);

	size_t pos = 0;
	if (negative)
	{
		buffer[pos++] = '-';
	}
	while (n > 0)
	{
		buffer[pos++] = scratch[--n];
	}
	buffer[pos] = '\0';
	return true;
}

} // namespace

/* ---------------------------------------------------------------------------------------------
 * <string.h>
 * ------------------------------------------------------------------------------------------- */

extern "C" int _stricmp(const char* a, const char* b)
{
	for (;; ++a, ++b)
	{
		int ca = ascii_lower(static_cast<unsigned char>(*a));
		int cb = ascii_lower(static_cast<unsigned char>(*b));
		if (ca != cb)
		{
			return ca < cb ? -1 : 1;
		}
		if (ca == 0)
		{
			return 0;
		}
	}
}

extern "C" int _strcmpi(const char* a, const char* b)
{
	return _stricmp(a, b);
}

extern "C" int _strnicmp(const char* a, const char* b, size_t count)
{
	for (size_t i = 0; i < count; ++i, ++a, ++b)
	{
		int ca = ascii_lower(static_cast<unsigned char>(*a));
		int cb = ascii_lower(static_cast<unsigned char>(*b));
		if (ca != cb)
		{
			return ca < cb ? -1 : 1;
		}
		if (ca == 0)
		{
			return 0;
		}
	}
	return 0;
}

extern "C" int stricmp(const char* a, const char* b)
{
	return _stricmp(a, b);
}

extern "C" int strnicmp(const char* a, const char* b, size_t count)
{
	return _strnicmp(a, b, count);
}

extern "C" int _memicmp(const void* a, const void* b, size_t count)
{
	const unsigned char* pa = static_cast<const unsigned char*>(a);
	const unsigned char* pb = static_cast<const unsigned char*>(b);
	for (size_t i = 0; i < count; ++i)
	{
		int ca = ascii_lower(pa[i]);
		int cb = ascii_lower(pb[i]);
		if (ca != cb)
		{
			return ca < cb ? -1 : 1;
		}
	}
	return 0;
}

extern "C" char* _strdup(const char* s)
{
	if (s == nullptr)
	{
		return nullptr;
	}
	size_t len = strlen(s) + 1;
	char* copy = static_cast<char*>(malloc(len));
	if (copy != nullptr)
	{
		memcpy(copy, s, len);
	}
	return copy;
}

// The generator of MSVC's multithreaded runtime, with its own sequence in every thread. The game
// places clouds and other scenery with fixed seeds, and scales results by the 15-bit RAND_MAX.
// The executable and each of its DLLs had a runtime of their own, so that audio did not disturb
// the game's sequence: CMakeLists.txt gives the units of each the functions named after it.
#define BW1_RANDOM_NUMBERS(module)                                          \
	static thread_local uint32_t randState_##module = 1;                    \
	extern "C" void srand_##module(unsigned seed)                           \
	{                                                                       \
		randState_##module = seed;                                          \
	}                                                                       \
	extern "C" int rand_##module(void)                                      \
	{                                                                       \
		randState_##module = randState_##module * 214013 + 2531011;         \
		return randState_##module >> 16 & RAND_MAX;                         \
	}
BW1_RANDOM_NUMBERS(runblack)
BW1_RANDOM_NUMBERS(LHAudio)
BW1_RANDOM_NUMBERS(LHDialog)
BW1_RANDOM_NUMBERS(LHLog)
BW1_RANDOM_NUMBERS(LHMultiplayer)
#undef BW1_RANDOM_NUMBERS

// For BW1_STATE_LOG (frame_replay.h).
extern "C" uint32_t bw1_rand_state(void) { return randState_runblack; }

// Equal elements end up in the order that MSVC's quicksort leaves them in, which the game depends on:
// a town's strongest desire is the first of its sorted ones, also when they are all the same.
extern "C" void bw1_qsort(void* base, size_t count, size_t width, int (*compare)(const void*, const void*))
{
	const size_t SelectionSortCount = 8;

	auto swap = [width](char* a, char* b) {
		if (a != b)
			std::swap_ranges(a, a + width, b);
	};
	if (count < 2 || width == 0)
		return;
	char* first = (char*)base;
	char* last = first + (count - 1) * width;
	if (count <= SelectionSortCount)
	{
		for (; last > first; last -= width)
		{
			char* largest = first;
			for (char* element = first + width; element <= last; element += width)
			{
				if (compare(element, largest) > 0)
					largest = element;
			}
			swap(largest, last);
		}
		return;
	}
	// The middle element partitions the others from the first place.
	swap(first + count / 2 * width, first);
	char* low = first;
	char* high = last + width;
	for (;;)
	{
		do
			low += width;
		while (low <= last && compare(low, first) <= 0);
		do
			high -= width;
		while (high > first && compare(high, first) >= 0);
		if (high < low)
			break;
		swap(high, low);
	}
	swap(first, high);
	bw1_qsort(first, (high - first) / width, width, compare);
	if (low < last)
		bw1_qsort(low, (last - low) / width + 1, width, compare);
}

// Probes the elements in the same order as MSVC's. An exploding object looks up its edges in a list that is
// sorted by length only, so which one it finds, if any, depends on that.
extern "C" void* bw1_bsearch(const void* key, const void* base, size_t count, size_t width,
                             int (*compare)(const void*, const void*))
{
	char* low = (char*)base;
	while (count > 1)
	{
		size_t before = (count - 1) / 2;
		char* middle = low + before * width;
		int order = compare(key, middle);
		if (order == 0)
			return middle;
		if (order < 0)
			count = before;
		else
		{
			low = middle + width;
			count /= 2;
		}
	}
	return count == 1 && compare(key, low) == 0 ? low : nullptr;
}

// GameSpy's nonport.c defines its own copy on non-Windows targets.
extern "C" __attribute__((weak)) char* _strlwr(char* s)
{
	for (char* p = s; *p != '\0'; ++p)
	{
		*p = static_cast<char>(ascii_lower(static_cast<unsigned char>(*p)));
	}
	return s;
}

extern "C" __attribute__((weak)) char* _strupr(char* s)
{
	for (char* p = s; *p != '\0'; ++p)
	{
		*p = static_cast<char>(ascii_upper(static_cast<unsigned char>(*p)));
	}
	return s;
}

extern "C" char* _strrev(char* s)
{
	size_t len = strlen(s);
	for (size_t i = 0, j = len; i + 1 < j; ++i, --j)
	{
		char t = s[i];
		s[i] = s[j - 1];
		s[j - 1] = t;
	}
	return s;
}

/* ---------------------------------------------------------------------------------------------
 * <stdlib.h>: numeric conversion and path splitting
 * ------------------------------------------------------------------------------------------- */

extern "C" char* _itoa(int value, char* buffer, int radix)
{
	bool negative = value < 0 && radix == 10;
	uint64_t magnitude = negative ? static_cast<uint64_t>(-static_cast<int64_t>(value))
	                              : static_cast<uint64_t>(static_cast<uint32_t>(value));
	if (!format_radix(magnitude, negative, buffer, radix))
	{
		errno = EINVAL;
		return nullptr;
	}
	return buffer;
}

extern "C" char* _ltoa(int32_t value, char* buffer, int radix)
{
	bool negative = value < 0 && radix == 10;
	uint64_t magnitude = negative ? static_cast<uint64_t>(-static_cast<int64_t>(value))
	                              : static_cast<uint64_t>(static_cast<uint32_t>(value));
	if (!format_radix(magnitude, negative, buffer, radix))
	{
		errno = EINVAL;
		return nullptr;
	}
	return buffer;
}

extern "C" char* _ultoa(uint32_t value, char* buffer, int radix)
{
	if (!format_radix(value, false, buffer, radix))
	{
		errno = EINVAL;
		return nullptr;
	}
	return buffer;
}

extern "C" char* _i64toa(int64_t value, char* buffer, int radix)
{
	bool negative = value < 0 && radix == 10;
	uint64_t magnitude = negative ? static_cast<uint64_t>(0) - static_cast<uint64_t>(value)
	                              : static_cast<uint64_t>(value);
	if (!format_radix(magnitude, negative, buffer, radix))
	{
		errno = EINVAL;
		return nullptr;
	}
	return buffer;
}

extern "C" char* _ui64toa(uint64_t value, char* buffer, int radix)
{
	if (!format_radix(value, false, buffer, radix))
	{
		errno = EINVAL;
		return nullptr;
	}
	return buffer;
}

extern "C" void _splitpath(const char* path, char* drive, char* dir, char* fname, char* ext)
{
	const char* p = path;

	/* Drive: a letter followed by a colon. */
	size_t drive_len = 0;
	if (p[0] != '\0' && p[1] == ':')
	{
		drive_len = 2;
	}
	if (drive != nullptr)
	{
		memcpy(drive, p, drive_len);
		drive[drive_len] = '\0';
	}
	p += drive_len;

	/* Directory: everything up to and including the last separator. */
	const char* last_sep = nullptr;
	for (const char* q = p; *q != '\0'; ++q)
	{
		if (is_separator(*q))
		{
			last_sep = q;
		}
	}
	const char* dir_end = last_sep != nullptr ? last_sep + 1 : p;
	if (dir != nullptr)
	{
		size_t n = static_cast<size_t>(dir_end - p);
		memcpy(dir, p, n);
		dir[n] = '\0';
	}

	/* Extension: from the last dot after the directory to the end. */
	const char* name_start = dir_end;
	const char* last_dot = nullptr;
	for (const char* q = name_start; *q != '\0'; ++q)
	{
		if (*q == '.')
		{
			last_dot = q;
		}
	}
	const char* name_end = last_dot != nullptr ? last_dot : name_start + strlen(name_start);

	if (fname != nullptr)
	{
		size_t n = static_cast<size_t>(name_end - name_start);
		memcpy(fname, name_start, n);
		fname[n] = '\0';
	}
	if (ext != nullptr)
	{
		strcpy(ext, name_end);
	}
}

extern "C" void _makepath(char* path, const char* drive, const char* dir, const char* fname, const char* ext)
{
	char* out = path;
	if (drive != nullptr && drive[0] != '\0')
	{
		*out++ = drive[0];
		*out++ = ':';
	}
	if (dir != nullptr && dir[0] != '\0')
	{
		size_t n = strlen(dir);
		memcpy(out, dir, n);
		out += n;
		if (!is_separator(out[-1]))
		{
			*out++ = '\\';
		}
	}
	if (fname != nullptr)
	{
		size_t n = strlen(fname);
		memcpy(out, fname, n);
		out += n;
	}
	if (ext != nullptr && ext[0] != '\0')
	{
		if (ext[0] != '.')
		{
			*out++ = '.';
		}
		size_t n = strlen(ext);
		memcpy(out, ext, n);
		out += n;
	}
	*out = '\0';
}

/* ---------------------------------------------------------------------------------------------
 * <stdio.h>: MSVC rounds %f differently, and snprintf reports truncation as -1 instead of the
 * would-be length.
 * ------------------------------------------------------------------------------------------- */

template<typename T>
static void Print(std::string& out, const std::string& spec, T value)
{
	std::string text(snprintf(nullptr, 0, spec.c_str(), value), 0);
	snprintf(text.data(), text.size() + 1, spec.c_str(), value);
	out += text;
}

static std::string Format(const char* format, va_list args)
{
	std::string out;
	for (const char* f = format; *f; f++)
	{
		if (*f != '%')
		{
			out += *f;
			continue;
		}
		std::string spec = "%";
		int decimals = -1;
		for (f++; *f && strchr("-+ #0123456789.*", *f); f++)
		{
			if (*f == '*')
			{
				spec += std::to_string(va_arg(args, int));
			}
			else
			{
				spec += *f;
			}
		}
		if (const size_t point = spec.find('.'); point != std::string::npos)
		{
			decimals = atoi(spec.c_str() + point + 1);
		}
		std::string size;
		for (; *f && strchr("hlLqjzt", *f); f++)
		{
			size += *f;
		}
		if (strncmp(f, "I64", 3) == 0)
		{
			size = "ll";
			f += 3;
		}
		spec += size + *f;
		switch (*f)
		{
			case '\0': return out;
			case '%': out += '%'; break;
			case 'd':
			case 'i':
			case 'u':
			case 'x':
			case 'X':
			case 'o':
				if (size == "l" || size == "z" || size == "t")
				{
					Print(out, spec, va_arg(args, long));
				}
				else if (size.empty() || size[0] == 'h')
				{
					Print(out, spec, va_arg(args, int));
				}
				else
				{
					Print(out, spec, va_arg(args, long long));
				}
				break;
			case 'c': Print(out, spec, va_arg(args, int)); break;
			case 's': Print(out, spec, va_arg(args, const char*)); break;
			case 'p': Print(out, spec, va_arg(args, void*)); break;
			case 'f': Print(out, spec, bw1::RoundedLikeMsvc(va_arg(args, double), decimals < 0 ? 6 : decimals)); break;
			case 'e':
			case 'E':
			case 'g':
			case 'G': Print(out, spec, va_arg(args, double)); break;
			default: BW1_UNIMPLEMENTED("sprintf with a conversion other than %diuxXocspfeEgG");
		}
	}
	return out;
}

extern "C" int bw1_vsprintf(char* buffer, const char* format, va_list args)
{
	const std::string text = Format(format, args);
	memcpy(buffer, text.c_str(), text.size() + 1);
	return static_cast<int>(text.size());
}

extern "C" int bw1_sprintf(char* buffer, const char* format, ...)
{
	va_list args;
	va_start(args, format);
	int n = bw1_vsprintf(buffer, format, args);
	va_end(args);
	return n;
}

extern "C" int _vsnprintf(char* buffer, size_t count, const char* format, va_list args)
{
	const std::string text = Format(format, args);
	if (count > 0)
	{
		const size_t copied = std::min(count - 1, text.size());
		memcpy(buffer, text.data(), copied);
		buffer[copied] = '\0';
	}
	return text.size() < count ? static_cast<int>(text.size()) : -1;
}

extern "C" int _snprintf(char* buffer, size_t count, const char* format, ...)
{
	va_list args;
	va_start(args, format);
	int n = _vsnprintf(buffer, count, format, args);
	va_end(args);
	return n;
}

#undef fscanf
#undef sscanf

// The format for the libc, in which every integer without I64 or h is 32 bits wide.
static std::string ScanFormat(const char* format)
{
	std::string out;
	for (const char* f = format; *f; f++)
	{
		out += *f;
		if (*f != '%')
		{
			continue;
		}
		if (f[1] == '%')
		{
			out += *++f;
			continue;
		}
		for (; f[1] && strchr("*0123456789", f[1]); f++)
		{
			out += f[1];
		}
		if (strncmp(f + 1, "I64", 3) == 0)
		{
			out += "ll";
			f += 3;
		}
		else if (f[1] == 'l' && f[2] && strchr("diuxXo", f[2]))
		{
			f++;
		}
	}
	return out;
}

int bw1_scan(FILE* file, const char* text, const char* format, const bw1_scan_target* targets, int count)
{
	constexpr int MOST = 16;
	int32_t longs[MOST];
	void* places[MOST];
	if (count > MOST)
	{
		BW1_UNIMPLEMENTED("scanf with more than 16 values");
	}
	for (int i = 0; i < MOST; i++)
	{
		places[i] = i < count ? targets[i].place : nullptr;
		if (i < count && targets[i].type != bw1_scan_target::OTHER)
		{
			longs[i] = static_cast<int32_t>(*static_cast<long*>(targets[i].place));
			places[i] = &longs[i];
		}
	}
	const std::string scan = ScanFormat(format);
	void** p = places;
	const int found =
		file ? fscanf(file, scan.c_str(), p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8], p[9], p[10], p[11],
	                    p[12], p[13], p[14], p[15])
			 : sscanf(text, scan.c_str(), p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8], p[9], p[10], p[11],
	                    p[12], p[13], p[14], p[15]);
	for (int i = 0; i < found; i++)
	{
		if (targets[i].type == bw1_scan_target::LONG)
		{
			*static_cast<long*>(targets[i].place) = longs[i];
		}
		else if (targets[i].type == bw1_scan_target::UNSIGNED_LONG)
		{
			*static_cast<unsigned long*>(targets[i].place) = static_cast<uint32_t>(longs[i]);
		}
	}
	return found;
}

/* ---------------------------------------------------------------------------------------------
 * Access checks, floating-point classification and control
 * ------------------------------------------------------------------------------------------- */

extern "C" int _putenv(const char* envstring)
{
	/* putenv keeps the pointer, so give it a private copy of the "NAME=value" string. */
	char* copy = _strdup(envstring);
	if (copy == nullptr)
	{
		errno = ENOMEM;
		return -1;
	}
	return putenv(copy);
}

extern "C" int _access(const char* path, int mode)
{
	return access(bw1::TranslatePath(path).c_str(), mode);
}

extern "C" int _finite(double x)
{
	return isfinite(x) ? 1 : 0;
}

extern "C" int _isnan(double x)
{
	return isnan(x) ? 1 : 0;
}

extern "C" int _isinf(double x)
{
	return isinf(x) ? 1 : 0;
}


extern "C" unsigned int _controlfp(unsigned int newValue, unsigned int mask)
{
	/* MSVC default control word: 53-bit precision, round to nearest, all exceptions masked.
	 * arm64 runs with exactly these settings, so the only accepted requests are ones that
	 * ask for the same state. Anything else would silently change arithmetic, so it stops. */
	const unsigned int kDefault = 0x0009001F;
	if (mask != 0 && (newValue & mask) != (kDefault & mask))
	{
		fprintf(stderr, "_controlfp: unsupported floating-point control change (new=%08x mask=%08x)\n", newValue, mask);
		abort();
	}
	return kDefault;
}

extern "C" void _tzset(void)
{
	tzset();
}

/* ---------------------------------------------------------------------------------------------
 * <io.h>: file descriptors. Descriptors are the POSIX ones. MSVC's text/binary distinction does
 * not exist here, so _setmode reports binary and accepts the request.
 * ------------------------------------------------------------------------------------------- */

extern "C" int _open(const char* path, int oflag, ...)
{
	int flags = 0;
	switch (oflag & 0x3)
	{
		case _O_RDONLY: flags |= O_RDONLY; break;
		case _O_WRONLY: flags |= O_WRONLY; break;
		case _O_RDWR: flags |= O_RDWR; break;
		default: errno = EINVAL; return -1;
	}
	if (oflag & _O_APPEND) flags |= O_APPEND;
	if (oflag & _O_CREAT) flags |= O_CREAT;
	if (oflag & _O_TRUNC) flags |= O_TRUNC;
	if (oflag & _O_EXCL) flags |= O_EXCL;

	mode_t mode = 0;
	if (oflag & _O_CREAT)
	{
		va_list args;
		va_start(args, oflag);
		mode = static_cast<mode_t>(va_arg(args, int));
		va_end(args);
	}
	return open(bw1::TranslatePath(path).c_str(), flags, mode);
}

extern "C" int _close(int fd)
{
	return close(fd);
}

extern "C" int _read(int fd, void* buffer, unsigned int count)
{
	return static_cast<int>(read(fd, buffer, count));
}

extern "C" int _write(int fd, const void* buffer, unsigned int count)
{
	return static_cast<int>(write(fd, buffer, count));
}

extern "C" int32_t _lseek(int fd, int32_t offset, int origin)
{
	return static_cast<int32_t>(lseek(fd, offset, origin));
}

extern "C" int32_t _filelength(int fd)
{
	struct stat st;
	if (fstat(fd, &st) != 0)
	{
		return -1;
	}
	return static_cast<int32_t>(st.st_size);
}

extern "C" int _chmod(const char* path, int mode)
{
	return chmod(bw1::TranslatePath(path).c_str(), static_cast<mode_t>(mode));
}

extern "C" int _unlink(const char* path)
{
	return unlink(bw1::TranslatePath(path).c_str());
}

extern "C" int _isatty(int fd)
{
	return isatty(fd);
}

extern "C" int _setmode(int fd, int mode)
{
	(void)fd;
	(void)mode;
	return _O_BINARY;
}

extern "C" int _eof(int fd)
{
	off_t here = lseek(fd, 0, SEEK_CUR);
	off_t end = lseek(fd, 0, SEEK_END);
	if (here < 0 || end < 0)
	{
		return -1;
	}
	lseek(fd, here, SEEK_SET);
	return here >= end ? 1 : 0;
}

extern "C" int _fileno(FILE* stream)
{
	return fileno(stream);
}

extern "C" FILE* _fdopen(int fd, const char* mode)
{
	return fdopen(fd, mode);
}

/* ---------------------------------------------------------------------------------------------
 * <direct.h>
 * ------------------------------------------------------------------------------------------- */

extern "C" int _mkdir(const char* dirname)
{
	return mkdir(bw1::TranslatePath(dirname).c_str(), 0777);
}

extern "C" int _rmdir(const char* dirname)
{
	return rmdir(bw1::TranslatePath(dirname).c_str());
}

extern "C" int _chdir(const char* dirname)
{
	return chdir(bw1::TranslatePath(dirname).c_str());
}

/* ---------------------------------------------------------------------------------------------
 * <stdio.h> path functions. The game passes Win32 paths to these directly, so they are defined
 * here, in the executable, and every reference in the executable binds to them. Each translates
 * the path first and then does what the libc function does.
 * ------------------------------------------------------------------------------------------- */

extern "C" FILE* fopen(const char* path, const char* mode)
{
	const bool update = strchr(mode, '+') != nullptr;
	int flags;
	char kind = mode[0];
	if (kind == 'r')
	{
		flags = update ? O_RDWR : O_RDONLY;
	}
	else if (kind == 'w')
	{
		flags = (update ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC;
	}
	else if (kind == 'a')
	{
		flags = (update ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND;
	}
	else
	{
		errno = EINVAL;
		return nullptr;
	}
	int fd = open(bw1::TranslatePath(path).c_str(), flags, 0666);
	if (fd < 0)
	{
		return nullptr;
	}
	// Only the base mode and '+' reach fdopen; the text/binary distinction does not exist here.
	std::string normalized(1, kind);
	if (update)
	{
		normalized += '+';
	}
	FILE* file = fdopen(fd, normalized.c_str());
	if (file == nullptr)
	{
		close(fd);
	}
	return file;
}

// Like C remove(): unlinks a file, or removes an empty directory.
extern "C" int remove(const char* path)
{
	std::string host = bw1::TranslatePath(path);
	if (unlink(host.c_str()) == 0)
	{
		return 0;
	}
	if (errno == EISDIR || errno == EPERM)
	{
		return rmdir(host.c_str());
	}
	return -1;
}

extern "C" int rename(const char* from, const char* to)
{
	// The system rename, found behind this definition so that the call does not come back here.
	typedef int (*RenameFunction)(const char*, const char*);
	static RenameFunction systemRename = reinterpret_cast<RenameFunction>(dlsym(RTLD_NEXT, "rename"));
	return systemRename(bw1::TranslatePath(from).c_str(), bw1::TranslatePath(to).c_str());
}

extern "C" char* _getcwd(char* buffer, int maxlen)
{
	if (buffer != nullptr)
	{
		return getcwd(buffer, static_cast<size_t>(maxlen));
	}
	/* Allocating form: MSVC returns a malloc'd copy when the buffer is NULL. */
	size_t size = maxlen > 0 ? static_cast<size_t>(maxlen) : PATH_MAX;
	char* out = static_cast<char*>(malloc(size));
	if (out == nullptr)
	{
		errno = ENOMEM;
		return nullptr;
	}
	if (getcwd(out, size) == nullptr)
	{
		free(out);
		return nullptr;
	}
	return out;
}

/* ---------------------------------------------------------------------------------------------
 * <malloc.h>, <process.h>
 * ------------------------------------------------------------------------------------------- */

extern "C" size_t _msize(void* memblock)
{
	return malloc_size(memblock);
}

extern "C" int _getpid(void)
{
	return static_cast<int>(getpid());
}

/* ---------------------------------------------------------------------------------------------
 * <process.h> threads. The handle is a waitable kernel object (compat/src/kernel_object.h): it is
 * signalled when the thread function returns or calls _endthread(ex).
 * ------------------------------------------------------------------------------------------- */

extern "C" uintptr_t _beginthread(void (*start_address)(void*), unsigned int stack_size, void* arglist)
{
	HANDLE thread = bw1::StartThread(
	    [start_address, arglist]() -> DWORD
	    {
		    start_address(arglist);
		    return 0;
	    },
	    stack_size);
	return thread != nullptr ? reinterpret_cast<uintptr_t>(thread) : static_cast<uintptr_t>(-1);
}

extern "C" void _endthread(void)
{
	bw1::ExitCurrentThread(0);
}

extern "C" uintptr_t _beginthreadex(void* security, unsigned int stack_size, unsigned int (*start_address)(void*), void* arglist, unsigned int initflag, unsigned int* thrdaddr)
{
	(void)security;
	if (initflag & CREATE_SUSPENDED)
	{
		BW1_UNIMPLEMENTED("_beginthreadex with CREATE_SUSPENDED");
	}
	HANDLE thread = bw1::StartThread(
	    [start_address, arglist]() -> DWORD { return start_address(arglist); }, stack_size);
	if (thread == nullptr)
	{
		return 0;
	}
	if (thrdaddr != nullptr)
	{
		*thrdaddr = static_cast<bw1::ThreadObject*>(static_cast<bw1::KernelObject*>(thread))->id;
	}
	return reinterpret_cast<uintptr_t>(thread);
}

extern "C" void _endthreadex(unsigned int retval)
{
	bw1::ExitCurrentThread(retval);
}

// The game reads some memory before it writes to it, such as the rows below a movie and the points of a
// creature's hair. There it finds the zeros of pages that are new from Windows. malloc gives out used memory.
void* operator new(size_t size)
{
	if (void* memory = calloc(1, std::max<size_t>(size, 1)))
	{
		return memory;
	}
	throw std::bad_alloc();
}
