// kernel32: clocks, system and file time conversions, and date/time formatting.
#include "frame_replay.h"
#ifdef BW1_UNREAL_BRIDGE
#include "bridge.h"
#endif
#include <sys/time.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#include "kernel_object.h"

namespace
{

// Seconds between 1601-01-01 (FILETIME epoch) and 1970-01-01 (Unix epoch).
constexpr int64_t kEpochDifferenceSeconds = 11644473600LL;

uint64_t TicksOf(const FILETIME& ft)
{
	return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

FILETIME FileTimeOf(uint64_t ticks)
{
	FILETIME ft;
	ft.dwLowDateTime = static_cast<DWORD>(ticks);
	ft.dwHighDateTime = static_cast<DWORD>(ticks >> 32);
	return ft;
}

// Splits a FILETIME into whole Unix seconds and the 0-999 millisecond remainder.
void UnixOf(const FILETIME& ft, int64_t* seconds, int* milliseconds)
{
	uint64_t ticks = TicksOf(ft);
	*seconds = static_cast<int64_t>(ticks / 10000000ULL) - kEpochDifferenceSeconds;
	*milliseconds = static_cast<int>((ticks / 10000ULL) % 1000ULL);
}

// Frame recordings have no calendar origin. Use Drydock's epoch for Win32
// dates and CRT time() so time-based random seeds follow the replay clock.
timeval WallTime()
{
	timeval result{};
	if (auto* replay = bw1::FrameReplay::Get())
	{
		const auto ns = replay->Nanoseconds();
		result.tv_sec = 991555200 + ns / 1000000000; // 2001-06-03 08:00 UTC
		result.tv_usec = ns % 1000000000 / 1000;
	}
#ifdef BW1_UNREAL_BRIDGE
	else if (bw1::bridge::Launched())
	{
		const auto us = bw1::bridge::WallTime();
		result.tv_sec = us / 1000000;
		result.tv_usec = us % 1000000;
	}
#endif
	else
		gettimeofday(&result, nullptr);
	return result;
}

struct DateTimeFields
{
	int year, month, weekday, day, hour, minute, second;
};

DateTimeFields FieldsOf(const SYSTEMTIME& st)
{
	return DateTimeFields{st.wYear, st.wMonth, st.wDayOfWeek, st.wDay, st.wHour, st.wMinute, st.wSecond};
}

DateTimeFields NowFields(bool local)
{
	time_t now = WallTime().tv_sec;
	struct tm tm;
	if (local)
	{
		localtime_r(&now, &tm);
	}
	else
	{
		gmtime_r(&now, &tm);
	}
	return DateTimeFields{tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_wday, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec};
}

const char* const kMonthNames[] = {"January", "February", "March",     "April",   "May",      "June",
                                   "July",    "August",   "September", "October", "November", "December"};
const char* const kWeekdayNames[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

// Expands the Win32 date/time picture characters (d, M, y, g, h, H, m, s, t) for the given fields.
// Other characters are copied, and text in single quotes is copied without its quotes.
std::string Expand(const char* picture, const DateTimeFields& f)
{
	std::string out;
	const std::string pic = picture;
	for (size_t i = 0; i < pic.size();)
	{
		char c = pic[i];
		if (c == '\'')
		{
			size_t end = pic.find('\'', i + 1);
			if (end == std::string::npos)
			{
				end = pic.size();
			}
			out += pic.substr(i + 1, end - i - 1);
			i = end + 1;
			continue;
		}
		if (!strchr("dMyghHmst", c))
		{
			out += c;
			i++;
			continue;
		}
		size_t run = 1;
		while (i + run < pic.size() && pic[i + run] == c)
		{
			run++;
		}
		i += run;

		char buffer[32];
		int hour12 = f.hour % 12 == 0 ? 12 : f.hour % 12;
		switch (c)
		{
			case 'd':
				if (run >= 4) out += kWeekdayNames[f.weekday % 7];
				else if (run == 3) out += std::string(kWeekdayNames[f.weekday % 7]).substr(0, 3);
				else
				{
					snprintf(buffer, sizeof(buffer), run == 2 ? "%02d" : "%d", f.day);
					out += buffer;
				}
				break;
			case 'M':
				if (run >= 4) out += kMonthNames[(f.month + 11) % 12];
				else if (run == 3) out += std::string(kMonthNames[(f.month + 11) % 12]).substr(0, 3);
				else
				{
					snprintf(buffer, sizeof(buffer), run == 2 ? "%02d" : "%d", f.month);
					out += buffer;
				}
				break;
			case 'y':
				if (run >= 4) snprintf(buffer, sizeof(buffer), "%04d", f.year);
				else if (run == 2) snprintf(buffer, sizeof(buffer), "%02d", f.year % 100);
				else snprintf(buffer, sizeof(buffer), "%d", f.year % 100);
				out += buffer;
				break;
			case 'g':
				out += "A.D.";
				break;
			case 'h':
				snprintf(buffer, sizeof(buffer), run == 2 ? "%02d" : "%d", hour12);
				out += buffer;
				break;
			case 'H':
				snprintf(buffer, sizeof(buffer), run == 2 ? "%02d" : "%d", f.hour);
				out += buffer;
				break;
			case 'm':
				snprintf(buffer, sizeof(buffer), run == 2 ? "%02d" : "%d", f.minute);
				out += buffer;
				break;
			case 's':
				snprintf(buffer, sizeof(buffer), run == 2 ? "%02d" : "%d", f.second);
				out += buffer;
				break;
			case 't':
				out += run >= 2 ? (f.hour < 12 ? "AM" : "PM") : (f.hour < 12 ? "A" : "P");
				break;
		}
	}
	return out;
}

// Removes every occurrence of needle from text.
std::string Without(std::string text, const char* needle)
{
	for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle))
	{
		text.erase(at, strlen(needle));
	}
	return text;
}

// Text from an A or W format string, narrowed. Only ASCII picture characters are meaningful.
std::string NarrowFormat(const char* text)
{
	return text != nullptr ? std::string(text) : std::string();
}
std::string NarrowFormat(const wchar_t* text)
{
	std::string out;
	for (; text != nullptr && *text != 0; text++)
	{
		out += static_cast<char>(*text);
	}
	return out;
}

// Copies text into a buffer of cch characters including the terminator. With cch == 0 nothing is
// written and the required size is returned. Returns 0 (and ERROR_INSUFFICIENT_BUFFER) if too small.
template<class Char> int CopyOut(const std::string& text, Char* out, int cch)
{
	int required = static_cast<int>(text.size()) + 1;
	if (cch == 0)
	{
		return required;
	}
	if (cch < required)
	{
		SetLastError(ERROR_INSUFFICIENT_BUFFER);
		return 0;
	}
	for (size_t i = 0; i < text.size(); i++)
	{
		out[i] = static_cast<Char>(static_cast<unsigned char>(text[i]));
	}
	out[text.size()] = 0;
	return required;
}

std::string DefaultDatePicture(DWORD flags)
{
	if (flags & DATE_LONGDATE)
	{
		return "dddd, MMMM dd, yyyy"; // as in US English until Windows 7
	}
	if (flags & DATE_YEARMONTH)
	{
		return "MMMM yyyy";
	}
	return "M/d/yyyy";
}

std::string DefaultTimePicture(DWORD flags)
{
	std::string picture = (flags & TIME_FORCE24HOURFORMAT) ? "HH:mm:ss" : "h:mm:ss tt";
	if (flags & TIME_NOSECONDS)
	{
		picture = Without(picture, ":ss");
	}
	if (flags & TIME_NOTIMEMARKER)
	{
		picture = Without(picture, " tt");
	}
	return picture;
}

} // namespace

extern "C" time_t bw1_time(time_t* destination)
{
	if (auto* replay = bw1::FrameReplay::Get())
		replay->AwaitMoment(bw1::FrameReplay::kLocalTime);
	const time_t seconds = WallTime().tv_sec;
	if (destination)
		*destination = seconds;
	return seconds;
}

FILETIME bw1::FileTimeFromUnix(time_t seconds, long nanoseconds)
{
	uint64_t ticks = static_cast<uint64_t>(static_cast<int64_t>(seconds) + kEpochDifferenceSeconds) * 10000000ULL;
	ticks += static_cast<uint64_t>(nanoseconds) / 100;
	return FileTimeOf(ticks);
}

/* ---------------------------------------------------------------------------------------------
 * Tick counters
 * ------------------------------------------------------------------------------------------- */

extern "C" unsigned long WINAPI GetTickCount(void)
{
	if (auto* replay = bw1::FrameReplay::Get())
		return replay->ReadTickMs(__builtin_return_address(0));
#ifdef BW1_UNREAL_BRIDGE
	if (bw1::bridge::Launched())
		return static_cast<DWORD>(bw1::bridge::Now() / 1000000);
#endif
	auto elapsed = std::chrono::steady_clock::now().time_since_epoch();
	// Win32 returns a DWORD that wraps every 49.7 days.
	return static_cast<DWORD>(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
}

extern "C" ULONGLONG WINAPI GetTickCount64(void)
{
	if (auto* replay = bw1::FrameReplay::Get())
		return replay->TickMs();
#ifdef BW1_UNREAL_BRIDGE
	if (bw1::bridge::Launched())
		return bw1::bridge::Now() / 1000000;
#endif
	auto elapsed = std::chrono::steady_clock::now().time_since_epoch();
	return static_cast<ULONGLONG>(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
}

extern "C" BOOL WINAPI QueryPerformanceCounter(LARGE_INTEGER* lpPerformanceCount)
{
	if (auto* replay = bw1::FrameReplay::Get())
	{
		lpPerformanceCount->QuadPart = replay->Nanoseconds();
		return TRUE;
	}
	// Also in real time with the bridge: the game only measures its sleeps with this, which are real.
	auto elapsed = std::chrono::steady_clock::now().time_since_epoch();
	lpPerformanceCount->QuadPart = std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
	return TRUE;
}

extern "C" BOOL WINAPI QueryPerformanceFrequency(LARGE_INTEGER* lpFrequency)
{
	lpFrequency->QuadPart = 1000000000LL; // nanoseconds, matching QueryPerformanceCounter
	return TRUE;
}

extern "C" void WINAPI Sleep(DWORD dwMilliseconds)
{
	if (dwMilliseconds == 0)
	{
		std::this_thread::yield();
		return;
	}
	if (bw1::ReplaySleep(dwMilliseconds))
		return;
	if (dwMilliseconds == INFINITE)
	{
		for (;;)
		{
			std::this_thread::sleep_for(std::chrono::hours(24));
		}
	}
	std::this_thread::sleep_for(std::chrono::milliseconds(dwMilliseconds));
}

extern "C" DWORD WINAPI SleepEx(DWORD dwMilliseconds, BOOL bAlertable)
{
	// APCs are never queued, so an alertable sleep behaves like a plain one and returns 0.
	(void)bAlertable;
	Sleep(dwMilliseconds);
	return 0;
}

extern "C" void _sleep(DWORD milliseconds)
{
	Sleep(milliseconds);
}

/* ---------------------------------------------------------------------------------------------
 * System and file time
 * ------------------------------------------------------------------------------------------- */

extern "C" void WINAPI GetSystemTime(LPSYSTEMTIME lpSystemTime)
{
	struct timeval now = WallTime();
	struct tm tm;
	gmtime_r(&now.tv_sec, &tm);
	lpSystemTime->wYear = static_cast<WORD>(tm.tm_year + 1900);
	lpSystemTime->wMonth = static_cast<WORD>(tm.tm_mon + 1);
	lpSystemTime->wDayOfWeek = static_cast<WORD>(tm.tm_wday);
	lpSystemTime->wDay = static_cast<WORD>(tm.tm_mday);
	lpSystemTime->wHour = static_cast<WORD>(tm.tm_hour);
	lpSystemTime->wMinute = static_cast<WORD>(tm.tm_min);
	lpSystemTime->wSecond = static_cast<WORD>(tm.tm_sec);
	lpSystemTime->wMilliseconds = static_cast<WORD>(now.tv_usec / 1000);
}

extern "C" void WINAPI GetLocalTime(LPSYSTEMTIME lpSystemTime)
{
	if (auto* replay = bw1::FrameReplay::Get())
		replay->AwaitMoment(bw1::FrameReplay::kLocalTime);
	struct timeval now = WallTime();
	struct tm tm;
	localtime_r(&now.tv_sec, &tm);
	lpSystemTime->wYear = static_cast<WORD>(tm.tm_year + 1900);
	lpSystemTime->wMonth = static_cast<WORD>(tm.tm_mon + 1);
	lpSystemTime->wDayOfWeek = static_cast<WORD>(tm.tm_wday);
	lpSystemTime->wDay = static_cast<WORD>(tm.tm_mday);
	lpSystemTime->wHour = static_cast<WORD>(tm.tm_hour);
	lpSystemTime->wMinute = static_cast<WORD>(tm.tm_min);
	lpSystemTime->wSecond = static_cast<WORD>(tm.tm_sec);
	lpSystemTime->wMilliseconds = static_cast<WORD>(now.tv_usec / 1000);
}

extern "C" void WINAPI GetSystemTimeAsFileTime(LPFILETIME lpSystemTimeAsFileTime)
{
	struct timeval now = WallTime();
	*lpSystemTimeAsFileTime = bw1::FileTimeFromUnix(now.tv_sec, now.tv_usec * 1000L);
}

extern "C" BOOL WINAPI SystemTimeToFileTime(const SYSTEMTIME* lpSystemTime, LPFILETIME lpFileTime)
{
	struct tm tm = {};
	tm.tm_year = lpSystemTime->wYear - 1900;
	tm.tm_mon = lpSystemTime->wMonth - 1;
	tm.tm_mday = lpSystemTime->wDay;
	tm.tm_hour = lpSystemTime->wHour;
	tm.tm_min = lpSystemTime->wMinute;
	tm.tm_sec = lpSystemTime->wSecond;
	time_t seconds = timegm(&tm);
	*lpFileTime = bw1::FileTimeFromUnix(seconds, lpSystemTime->wMilliseconds * 1000000L);
	return TRUE;
}

extern "C" BOOL WINAPI FileTimeToSystemTime(const FILETIME* lpFileTime, LPSYSTEMTIME lpSystemTime)
{
	int64_t seconds;
	int milliseconds;
	UnixOf(*lpFileTime, &seconds, &milliseconds);
	time_t t = static_cast<time_t>(seconds);
	struct tm tm;
	gmtime_r(&t, &tm);
	lpSystemTime->wYear = static_cast<WORD>(tm.tm_year + 1900);
	lpSystemTime->wMonth = static_cast<WORD>(tm.tm_mon + 1);
	lpSystemTime->wDayOfWeek = static_cast<WORD>(tm.tm_wday);
	lpSystemTime->wDay = static_cast<WORD>(tm.tm_mday);
	lpSystemTime->wHour = static_cast<WORD>(tm.tm_hour);
	lpSystemTime->wMinute = static_cast<WORD>(tm.tm_min);
	lpSystemTime->wSecond = static_cast<WORD>(tm.tm_sec);
	lpSystemTime->wMilliseconds = static_cast<WORD>(milliseconds);
	return TRUE;
}

extern "C" BOOL WINAPI FileTimeToLocalFileTime(const FILETIME* lpFileTime, LPFILETIME lpLocalFileTime)
{
	int64_t seconds;
	int milliseconds;
	UnixOf(*lpFileTime, &seconds, &milliseconds);
	time_t t = static_cast<time_t>(seconds);
	struct tm tm;
	localtime_r(&t, &tm);
	const int64_t offsetTicks = static_cast<int64_t>(tm.tm_gmtoff) * 10000000LL;
	*lpLocalFileTime = FileTimeOf(static_cast<uint64_t>(static_cast<int64_t>(TicksOf(*lpFileTime)) + offsetTicks));
	return TRUE;
}

// Packs a FILETIME into MS-DOS date and time words. The time is used as given, without a time zone
// conversion, as the Win32 function does. Times outside 1980-2107 are rejected.
extern "C" BOOL CoFileTimeToDosDateTime(const FILETIME* lpFileTime, WORD* lpDosDate, WORD* lpDosTime)
{
	int64_t seconds;
	int milliseconds;
	UnixOf(*lpFileTime, &seconds, &milliseconds);
	time_t t = static_cast<time_t>(seconds);
	struct tm tm;
	gmtime_r(&t, &tm);
	if (tm.tm_year + 1900 < 1980 || tm.tm_year + 1900 > 2107)
	{
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	*lpDosDate = static_cast<WORD>(((tm.tm_year + 1900 - 1980) << 9) | ((tm.tm_mon + 1) << 5) | tm.tm_mday);
	*lpDosTime = static_cast<WORD>((tm.tm_hour << 11) | (tm.tm_min << 5) | (tm.tm_sec / 2));
	return TRUE;
}

/* ---------------------------------------------------------------------------------------------
 * Date and time formatting, en-US only. Locale arguments are ignored.
 * ------------------------------------------------------------------------------------------- */

namespace
{

template<class Char> int DateFormat(DWORD dwFlags, const SYSTEMTIME* lpDate, const std::string& picture, Char* out, int cch)
{
	DateTimeFields fields = lpDate != nullptr ? FieldsOf(*lpDate) : NowFields(true);
	std::string text = Expand(picture.empty() ? DefaultDatePicture(dwFlags).c_str() : picture.c_str(), fields);
	return CopyOut(text, out, cch);
}

template<class Char> int TimeFormat(DWORD dwFlags, const SYSTEMTIME* lpTime, const std::string& picture, Char* out, int cch)
{
	DateTimeFields fields = lpTime != nullptr ? FieldsOf(*lpTime) : NowFields(true);
	std::string text = Expand(picture.empty() ? DefaultTimePicture(dwFlags).c_str() : picture.c_str(), fields);
	return CopyOut(text, out, cch);
}

} // namespace

extern "C" int WINAPI GetDateFormatA(LCID Locale, DWORD dwFlags, const SYSTEMTIME* lpDate, LPCSTR lpFormat, LPSTR lpDateStr,
                                     int cchDate)
{
	(void)Locale;
	return DateFormat(dwFlags, lpDate, NarrowFormat(lpFormat), lpDateStr, cchDate);
}

extern "C" int WINAPI GetDateFormatW(LCID Locale, DWORD dwFlags, const SYSTEMTIME* lpDate, LPCWSTR lpFormat,
                                     LPWSTR lpDateStr, int cchDate)
{
	(void)Locale;
	return DateFormat(dwFlags, lpDate, NarrowFormat(lpFormat), lpDateStr, cchDate);
}

extern "C" int WINAPI GetTimeFormatA(LCID Locale, DWORD dwFlags, const SYSTEMTIME* lpTime, LPCSTR lpFormat, LPSTR lpTimeStr,
                                     int cchTime)
{
	(void)Locale;
	return TimeFormat(dwFlags, lpTime, NarrowFormat(lpFormat), lpTimeStr, cchTime);
}

extern "C" int WINAPI GetTimeFormatW(LCID Locale, DWORD dwFlags, const SYSTEMTIME* lpTime, LPCWSTR lpFormat,
                                     LPWSTR lpTimeStr, int cchTime)
{
	(void)Locale;
	return TimeFormat(dwFlags, lpTime, NarrowFormat(lpFormat), lpTimeStr, cchTime);
}
