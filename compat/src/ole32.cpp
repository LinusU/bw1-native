// COM (ole32) for the native port. There are no COM servers here: DirectMusic is not implemented,
// so every CoCreateInstance reports its class as unregistered. The game's LHAudio layer handles
// that by disabling MIDI music (LH_AudioSystem::LHMidiOpen returns false and wave audio carries on).
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <ctime>

// Reports the class that was asked for, once per call, so a run without music says why.
static void ReportUnregisteredClass(REFCLSID rclsid)
{
	fprintf(stderr,
	        "CoCreateInstance: class {%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X} is not registered "
	        "(COM servers are not implemented)\n",
	        static_cast<unsigned long>(rclsid.Data1), rclsid.Data2, rclsid.Data3, rclsid.Data4[0], rclsid.Data4[1],
	        rclsid.Data4[2], rclsid.Data4[3], rclsid.Data4[4], rclsid.Data4[5], rclsid.Data4[6], rclsid.Data4[7]);
}

HRESULT CoInitialize(LPVOID pvReserved)
{
	return S_OK;
}

void CoUninitialize(void) {}

HRESULT CoCreateInstance(REFCLSID rclsid, LPUNKNOWN pUnkOuter, DWORD dwClsContext, REFIID riid, LPVOID* ppv)
{
	if (ppv == NULL)
		return E_INVALIDARG;
	*ppv = NULL;
	ReportUnregisteredClass(rclsid);
	return REGDB_E_CLASSNOTREG;
}

// Converts a FILETIME (100 ns ticks since 1601) to MS-DOS date and time, using the value as given
// (no time-zone conversion, as with FileTimeToDosDateTime). Fails for years outside 1980-2107.
BOOL CoFileTimeToDosDateTime(const FILETIME* file_time, WORD* dos_date, WORD* dos_time)
{
	if (file_time == NULL || dos_date == NULL || dos_time == NULL)
		return FALSE;
	uint64_t ticks = (static_cast<uint64_t>(file_time->dwHighDateTime) << 32) | file_time->dwLowDateTime;
	// Seconds between 1601-01-01 and 1970-01-01.
	const int64_t epoch_offset = 11644473600LL;
	time_t        seconds = static_cast<time_t>(static_cast<int64_t>(ticks / 10000000ULL) - epoch_offset);
	struct tm     parts;
	if (gmtime_r(&seconds, &parts) == NULL)
		return FALSE;
	int year = parts.tm_year + 1900;
	if (year < 1980 || year > 2107)
		return FALSE;
	*dos_date = static_cast<WORD>(((year - 1980) << 9) | ((parts.tm_mon + 1) << 5) | parts.tm_mday);
	*dos_time = static_cast<WORD>((parts.tm_hour << 11) | (parts.tm_min << 5) | (parts.tm_sec / 2));
	return TRUE;
}
