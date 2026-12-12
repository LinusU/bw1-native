// kernel32: last-error state, identity and version queries, module stubs, code pages and the
// serial-port functions (which always fail).
#include <errno.h>
#include <limits.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <unistd.h>

#include <wchar.h>

#include <cstdint>
#include <string>
#include <vector>

#include "kernel_object.h"
#include "platform.h"
#include "script_library/script_library.h"

static_assert(sizeof(wchar_t) == 2, "kernel32 code pages assume UTF-16 wchar_t (-fshort-wchar)");

using bw1::SetLastErrorFromErrno;

namespace
{

thread_local DWORD t_lastError = 0;
DWORD g_errorMode = 0;

// Module handle returned for the executable (GetModuleHandleA(NULL)).
char g_mainModuleTag;

struct MessageText
{
	DWORD code;
	const char* text;
};

const MessageText kMessages[] = {
    {0, "The operation completed successfully."},
    {2, "The system cannot find the file specified."},
    {3, "The system cannot find the path specified."},
    {5, "Access is denied."},
    {6, "The handle is invalid."},
    {8, "Not enough storage is available to process this command."},
    {18, "There are no more files."},
    {80, "The file exists."},
    {87, "The parameter is incorrect."},
    {122, "The data area passed to a system call is too small."},
    {126, "The specified module could not be found."},
    {127, "The specified procedure could not be found."},
    {183, "Cannot create a file when that file already exists."},
};

// Code points to UTF-16 units (surrogate pairs above U+FFFF). Units are kept in a vector of
// uint16_t: std::vector<uint16_t> is not usable with -fshort-wchar, since the C++ library expects 4-byte wchar_t.
void AppendUtf16(std::vector<uint16_t>& out, uint32_t codePoint)
{
	if (codePoint >= 0x10000)
	{
		codePoint -= 0x10000;
		out.push_back(static_cast<uint16_t>(0xD800 + (codePoint >> 10)));
		out.push_back(static_cast<uint16_t>(0xDC00 + (codePoint & 0x3FF)));
	}
	else
	{
		out.push_back(static_cast<uint16_t>(codePoint));
	}
}

// Decodes UTF-8 into UTF-16 units. Malformed sequences become U+FFFD.
std::vector<uint16_t> DecodeUtf8(const char* bytes, size_t length)
{
	std::vector<uint16_t> out;
	for (size_t i = 0; i < length;)
	{
		unsigned char lead = static_cast<unsigned char>(bytes[i]);
		size_t extra = lead < 0x80 ? 0 : (lead >> 5) == 6 ? 1 : (lead >> 4) == 14 ? 2 : (lead >> 3) == 30 ? 3 : 0;
		uint32_t codePoint = extra == 0 ? lead : (lead & (0x3F >> extra));
		bool valid = lead >= 0x80 ? (extra != 0) : true;
		for (size_t k = 1; valid && k <= extra; k++)
		{
			if (i + k >= length || (static_cast<unsigned char>(bytes[i + k]) & 0xC0) != 0x80)
			{
				valid = false;
				break;
			}
			codePoint = (codePoint << 6) | (static_cast<unsigned char>(bytes[i + k]) & 0x3F);
		}
		if (!valid)
		{
			AppendUtf16(out, 0xFFFD);
			i += 1;
			continue;
		}
		AppendUtf16(out, codePoint);
		i += extra + 1;
	}
	return out;
}

// Encodes UTF-16 units as UTF-8. Unpaired surrogates become U+FFFD.
std::string EncodeUtf8(const wchar_t* units, size_t count)
{
	std::string out;
	for (size_t i = 0; i < count; i++)
	{
		uint32_t c = static_cast<uint16_t>(units[i]);
		if (c >= 0xD800 && c <= 0xDBFF && i + 1 < count && static_cast<uint16_t>(units[i + 1]) >= 0xDC00 &&
		    static_cast<uint16_t>(units[i + 1]) <= 0xDFFF)
		{
			c = 0x10000 + ((c - 0xD800) << 10) + (static_cast<uint16_t>(units[++i]) - 0xDC00);
		}
		else if (c >= 0xD800 && c <= 0xDFFF)
		{
			c = 0xFFFD;
		}
		if (c < 0x80)
		{
			out += static_cast<char>(c);
		}
		else if (c < 0x800)
		{
			out += static_cast<char>(0xC0 | (c >> 6));
			out += static_cast<char>(0x80 | (c & 0x3F));
		}
		else if (c < 0x10000)
		{
			out += static_cast<char>(0xE0 | (c >> 12));
			out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
			out += static_cast<char>(0x80 | (c & 0x3F));
		}
		else
		{
			out += static_cast<char>(0xF0 | (c >> 18));
			out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
			out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
			out += static_cast<char>(0x80 | (c & 0x3F));
		}
	}
	return out;
}

bool IsLatin1CodePage(UINT codePage)
{
	return codePage == CP_ACP || codePage == 1252;
}

// Hostname without its domain, truncated to the NetBIOS limit.
std::string ComputerName()
{
	char host[256] = {0};
	gethostname(host, sizeof(host) - 1);
	std::string name = host;
	size_t dot = name.find('.');
	if (dot != std::string::npos)
	{
		name.resize(dot);
	}
	if (name.size() > MAX_COMPUTERNAME_LENGTH)
	{
		name.resize(MAX_COMPUTERNAME_LENGTH);
	}
	return name;
}

std::string LoginName()
{
	const char* env = getenv("USER");
	if (env != nullptr && *env != '\0')
	{
		return env;
	}
	struct passwd* entry = getpwuid(getuid());
	return entry != nullptr ? entry->pw_name : std::string();
}

} // namespace

namespace bw1
{

void SetLastErrorFromErrno(int err)
{
	DWORD code;
	switch (err)
	{
		case 0: code = ERROR_GEN_FAILURE; break;
		case ENOENT: code = ERROR_FILE_NOT_FOUND; break;
		case ENOTDIR: code = ERROR_PATH_NOT_FOUND; break;
		case EACCES:
		case EPERM:
		case EISDIR:
		case EROFS: code = ERROR_ACCESS_DENIED; break;
		case EBADF: code = ERROR_INVALID_HANDLE; break;
		case EMFILE:
		case ENFILE: code = ERROR_TOO_MANY_OPEN_FILES; break;
		case ENOMEM: code = ERROR_NOT_ENOUGH_MEMORY; break;
		case EEXIST: code = ERROR_FILE_EXISTS; break;
		case EXDEV: code = ERROR_NOT_SAME_DEVICE; break;
		case EINVAL: code = ERROR_INVALID_PARAMETER; break;
		case ENOSPC: code = ERROR_DISK_FULL; break;
		case ENOTEMPTY: code = ERROR_DIR_NOT_EMPTY; break;
		case ENAMETOOLONG: code = ERROR_BAD_PATHNAME; break;
		default: code = ERROR_GEN_FAILURE; break;
	}
	SetLastError(code);
}

} // namespace bw1

/* ---------------------------------------------------------------------------------------------
 * Last error
 * ------------------------------------------------------------------------------------------- */

extern "C" DWORD WINAPI GetLastError(void)
{
	return t_lastError;
}

extern "C" void WINAPI SetLastError(DWORD dwErrCode)
{
	t_lastError = dwErrCode;
}

extern "C" DWORD WINAPI FormatMessageA(DWORD dwFlags, LPCVOID lpSource, DWORD dwMessageId, DWORD dwLanguageId,
                                       LPSTR lpBuffer, DWORD nSize, va_list* Arguments)
{
	(void)lpSource;
	(void)dwLanguageId;
	(void)Arguments;
	if (dwFlags & (FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_ARGUMENT_ARRAY))
	{
		BW1_UNIMPLEMENTED("FormatMessageA from a string, a module or an argument array");
	}

	std::string text;
	for (const MessageText& message : kMessages)
	{
		if (message.code == dwMessageId)
		{
			text = message.text;
			break;
		}
	}
	if (text.empty())
	{
		char unknown[64];
		snprintf(unknown, sizeof(unknown), "Unknown error (0x%lx).", static_cast<unsigned long>(dwMessageId));
		text = unknown;
	}
	text += "\r\n";

	if (dwFlags & FORMAT_MESSAGE_ALLOCATE_BUFFER)
	{
		char* copy = static_cast<char*>(malloc(text.size() + 1));
		if (copy == nullptr)
		{
			SetLastError(ERROR_NOT_ENOUGH_MEMORY);
			return 0;
		}
		memcpy(copy, text.c_str(), text.size() + 1);
		*reinterpret_cast<char**>(lpBuffer) = copy;
		return static_cast<DWORD>(text.size());
	}
	if (nSize <= text.size())
	{
		SetLastError(ERROR_INSUFFICIENT_BUFFER);
		return 0;
	}
	memcpy(lpBuffer, text.c_str(), text.size() + 1);
	return static_cast<DWORD>(text.size());
}

/* ---------------------------------------------------------------------------------------------
 * Debugging and process identity
 * ------------------------------------------------------------------------------------------- */

extern "C" void WINAPI DebugBreak(void)
{
	__builtin_debugtrap();
}

extern "C" void WINAPI OutputDebugStringA(LPCSTR lpOutputString)
{
	fputs(lpOutputString, stderr);
}

extern "C" HANDLE WINAPI OpenProcess(DWORD dwDesiredAccess, BOOL bInheritHandle, DWORD dwProcessId)
{
	(void)dwDesiredAccess;
	(void)bInheritHandle;
	(void)dwProcessId;
	SetLastError(ERROR_ACCESS_DENIED);
	return nullptr;
}

extern "C" LPSTR WINAPI GetCommandLineA(void)
{
	return const_cast<char*>(bw1::g_commandLine.c_str());
}

// Reports Windows 98: the game's checks for NT and Windows XP then take their ordinary paths.
extern "C" BOOL WINAPI GetVersionExA(LPOSVERSIONINFOA lpVersionInformation)
{
	lpVersionInformation->dwMajorVersion = 4;
	lpVersionInformation->dwMinorVersion = 10;
	lpVersionInformation->dwBuildNumber = 2222;
	lpVersionInformation->dwPlatformId = VER_PLATFORM_WIN32_WINDOWS;
	memset(lpVersionInformation->szCSDVersion, 0, sizeof(lpVersionInformation->szCSDVersion));
	return TRUE;
}

extern "C" DWORD WINAPI GetComputerNameA(LPSTR lpBuffer, LPDWORD nSize)
{
	std::string name = ComputerName();
	if (*nSize <= name.size())
	{
		*nSize = static_cast<DWORD>(name.size() + 1);
		SetLastError(ERROR_BUFFER_OVERFLOW);
		return FALSE;
	}
	memcpy(lpBuffer, name.c_str(), name.size() + 1);
	*nSize = static_cast<DWORD>(name.size());
	return TRUE;
}

extern "C" BOOL WINAPI GetUserNameA(LPSTR lpBuffer, LPDWORD pcbBuffer)
{
	std::string name = LoginName();
	if (*pcbBuffer <= name.size())
	{
		*pcbBuffer = static_cast<DWORD>(name.size() + 1);
		SetLastError(ERROR_INSUFFICIENT_BUFFER);
		return FALSE;
	}
	memcpy(lpBuffer, name.c_str(), name.size() + 1);
	*pcbBuffer = static_cast<DWORD>(name.size() + 1);
	return TRUE;
}

extern "C" BOOL WINAPI GetUserNameW(LPWSTR lpBuffer, LPDWORD pcbBuffer)
{
	std::string name = LoginName();
	if (*pcbBuffer <= name.size())
	{
		*pcbBuffer = static_cast<DWORD>(name.size() + 1);
		SetLastError(ERROR_INSUFFICIENT_BUFFER);
		return FALSE;
	}
	for (size_t i = 0; i < name.size(); i++)
	{
		lpBuffer[i] = static_cast<wchar_t>(static_cast<unsigned char>(name[i]));
	}
	lpBuffer[name.size()] = 0;
	*pcbBuffer = static_cast<DWORD>(name.size() + 1);
	return TRUE;
}

/* ---------------------------------------------------------------------------------------------
 * Modules. The game is one executable and loads no DLLs through Win32, so nothing else resolves.
 * ------------------------------------------------------------------------------------------- */

extern "C" HMODULE WINAPI GetModuleHandleA(LPCSTR lpModuleName)
{
	if (lpModuleName == nullptr)
	{
		return reinterpret_cast<HMODULE>(&g_mainModuleTag);
	}
	SetLastError(ERROR_MOD_NOT_FOUND);
	return nullptr;
}

// The executable is taken to live in the working directory, as the game is started from there.
extern "C" DWORD WINAPI GetModuleFileNameA(HMODULE hModule, LPSTR lpFilename, DWORD nSize)
{
	if (hModule != nullptr && hModule != reinterpret_cast<HMODULE>(&g_mainModuleTag))
	{
		BW1_UNIMPLEMENTED("GetModuleFileNameA for a module other than the executable");
	}
	char cwd[PATH_MAX];
	if (getcwd(cwd, sizeof(cwd)) == nullptr)
	{
		SetLastErrorFromErrno(errno);
		return 0;
	}
	std::string path = "C:";
	for (const char* c = cwd; *c != '\0'; c++)
	{
		path += *c == '/' ? '\\' : *c;
	}
	path += "\\runblack.exe";
	if (nSize <= path.size())
	{
		SetLastError(ERROR_INSUFFICIENT_BUFFER);
		return nSize;
	}
	memcpy(lpFilename, path.c_str(), path.size() + 1);
	return static_cast<DWORD>(path.size());
}

namespace
{
// Replaced plugin DLLs. A builtin module's HMODULE is the address of its BuiltinModule.
const bw1::BuiltinModule* const kBuiltinModules[] = {
    &bw1::script_library::Module,
};

const bw1::BuiltinModule* FindBuiltinModule(const char* file_name)
{
	if (file_name == nullptr)
	{
		return nullptr;
	}
	const char* base = file_name;
	for (const char* c = file_name; *c != '\0'; c++)
	{
		if (*c == '\\' || *c == '/')
		{
			base = c + 1;
		}
	}
	size_t length = strlen(base);
	if (length >= 4 && strcasecmp(base + length - 4, ".dll") == 0)
	{
		length -= 4;
	}
	for (const bw1::BuiltinModule* module : kBuiltinModules)
	{
		if (strlen(module->name) == length && strncasecmp(module->name, base, length) == 0)
		{
			return module;
		}
	}
	return nullptr;
}

bool IsBuiltinModule(HMODULE handle)
{
	for (const bw1::BuiltinModule* module : kBuiltinModules)
	{
		if (handle == reinterpret_cast<HMODULE>(const_cast<bw1::BuiltinModule*>(module)))
		{
			return true;
		}
	}
	return false;
}
} // namespace

extern "C" HMODULE WINAPI LoadLibraryA(LPCSTR lpLibFileName)
{
	if (const bw1::BuiltinModule* module = FindBuiltinModule(lpLibFileName))
	{
		return reinterpret_cast<HMODULE>(const_cast<bw1::BuiltinModule*>(module));
	}
	SetLastError(ERROR_MOD_NOT_FOUND);
	return nullptr;
}

extern "C" HMODULE WINAPI LoadLibraryExA(LPCSTR lpLibFileName, HANDLE hFile, DWORD dwFlags)
{
	(void)hFile;
	(void)dwFlags;
	return LoadLibraryA(lpLibFileName);
}

extern "C" BOOL WINAPI FreeLibrary(HMODULE hLibModule)
{
	(void)hLibModule;
	return TRUE;
}

extern "C" FARPROC WINAPI GetProcAddress(HMODULE hModule, LPCSTR lpProcName)
{
	if (IsBuiltinModule(hModule) && lpProcName != nullptr && reinterpret_cast<uintptr_t>(lpProcName) > 0xffff)
	{
		const bw1::BuiltinModule* module = reinterpret_cast<const bw1::BuiltinModule*>(hModule);
		for (size_t i = 0; i < module->export_count; i++)
		{
			if (strcmp(module->exports[i].name, lpProcName) == 0)
			{
				return reinterpret_cast<FARPROC>(module->exports[i].address);
			}
		}
	}
	SetLastError(ERROR_PROC_NOT_FOUND);
	return nullptr;
}

/* ---------------------------------------------------------------------------------------------
 * Arithmetic and code pages
 * ------------------------------------------------------------------------------------------- */

// number * numerator / denominator, rounded half away from zero, as Win32 does. -1 on division by
// zero or when the result does not fit an int.
extern "C" int WINAPI MulDiv(int nNumber, int nNumerator, int nDenominator)
{
	if (nDenominator == 0)
	{
		return -1;
	}
	int64_t product = static_cast<int64_t>(nNumber) * static_cast<int64_t>(nNumerator);
	int64_t half = static_cast<int64_t>(nDenominator) / 2;
	bool negative = (product < 0) != (nDenominator < 0);
	product = negative ? product - half : product + half;
	int64_t result = product / nDenominator;
	if (result > INT_MAX || result < INT_MIN)
	{
		return -1;
	}
	return static_cast<int>(result);
}

extern "C" int WINAPI MultiByteToWideChar(UINT CodePage, DWORD dwFlags, LPCSTR lpMultiByteStr, int cbMultiByte,
                                          LPWSTR lpWideCharStr, int cchWideChar)
{
	(void)dwFlags;
	if (!IsLatin1CodePage(CodePage) && CodePage != CP_UTF8)
	{
		BW1_UNIMPLEMENTED("MultiByteToWideChar for a code page other than ANSI (1252) and UTF-8");
	}
	if (lpMultiByteStr == nullptr)
	{
		SetLastError(ERROR_INVALID_PARAMETER);
		return 0;
	}
	size_t length = cbMultiByte == -1 ? strlen(lpMultiByteStr) + 1 : static_cast<size_t>(cbMultiByte);

	std::vector<uint16_t> units;
	if (IsLatin1CodePage(CodePage))
	{
		for (size_t i = 0; i < length; i++)
		{
			units.push_back(static_cast<uint16_t>(static_cast<unsigned char>(lpMultiByteStr[i])));
		}
	}
	else
	{
		units = DecodeUtf8(lpMultiByteStr, length);
	}

	int needed = static_cast<int>(units.size());
	if (cchWideChar == 0)
	{
		return needed;
	}
	if (needed > cchWideChar)
	{
		SetLastError(ERROR_INSUFFICIENT_BUFFER);
		return 0;
	}
	for (int i = 0; i < needed; i++)
	{
		lpWideCharStr[i] = static_cast<wchar_t>(units[i]);
	}
	return needed;
}

extern "C" int WINAPI WideCharToMultiByte(UINT CodePage, DWORD dwFlags, LPCWSTR lpWideCharStr, int cchWideChar,
                                          LPSTR lpMultiByteStr, int cbMultiByte, LPCSTR lpDefaultChar,
                                          BOOL* lpUsedDefaultChar)
{
	(void)dwFlags;
	(void)lpDefaultChar;
	if (!IsLatin1CodePage(CodePage) && CodePage != CP_UTF8)
	{
		BW1_UNIMPLEMENTED("WideCharToMultiByte for a code page other than ANSI (1252) and UTF-8");
	}
	if (lpWideCharStr == nullptr)
	{
		SetLastError(ERROR_INVALID_PARAMETER);
		return 0;
	}
	size_t count = cchWideChar == -1 ? wcslen(lpWideCharStr) + 1 : static_cast<size_t>(cchWideChar);

	std::string bytes;
	bool usedDefault = false;
	if (CodePage == CP_UTF8)
	{
		bytes = EncodeUtf8(lpWideCharStr, count);
	}
	else
	{
		// Characters outside Latin-1 become the default character, '?' (the default is not configurable).
		for (size_t i = 0; i < count; i++)
		{
			uint16_t unit = static_cast<uint16_t>(lpWideCharStr[i]);
			if (unit > 0xFF)
			{
				bytes += '?';
				usedDefault = true;
			}
			else
			{
				bytes += static_cast<char>(unit);
			}
		}
	}

	if (lpUsedDefaultChar != nullptr)
	{
		*lpUsedDefaultChar = usedDefault ? TRUE : FALSE;
	}
	int needed = static_cast<int>(bytes.size());
	if (cbMultiByte == 0)
	{
		return needed;
	}
	if (needed > cbMultiByte)
	{
		SetLastError(ERROR_INSUFFICIENT_BUFFER);
		return 0;
	}
	memcpy(lpMultiByteStr, bytes.data(), bytes.size());
	return needed;
}

// Only single-byte code pages are supported, so no byte is ever a lead byte.
extern "C" BOOL WINAPI IsDBCSLeadByte(BYTE TestChar)
{
	(void)TestChar;
	return FALSE;
}

extern "C" DWORD WINAPI SetErrorMode(UINT uMode)
{
	DWORD previous = g_errorMode;
	g_errorMode = uMode;
	return previous;
}

/* ---------------------------------------------------------------------------------------------
 * Serial ports. No COM port can be opened (CreateFileA refuses device names), so these fail.
 * ------------------------------------------------------------------------------------------- */

static BOOL SerialUnsupported()
{
	SetLastError(ERROR_NOT_SUPPORTED);
	return FALSE;
}

extern "C" BOOL WINAPI ClearCommError(HANDLE hFile, LPDWORD lpErrors, LPCOMSTAT lpStat)
{
	(void)hFile;
	(void)lpErrors;
	(void)lpStat;
	return SerialUnsupported();
}

extern "C" BOOL WINAPI GetCommState(HANDLE hFile, LPDCB lpDCB)
{
	(void)hFile;
	(void)lpDCB;
	return SerialUnsupported();
}

extern "C" BOOL WINAPI SetCommState(HANDLE hFile, LPDCB lpDCB)
{
	(void)hFile;
	(void)lpDCB;
	return SerialUnsupported();
}

extern "C" BOOL WINAPI SetCommMask(HANDLE hFile, DWORD dwEvtMask)
{
	(void)hFile;
	(void)dwEvtMask;
	return SerialUnsupported();
}

extern "C" BOOL WINAPI GetCommMask(HANDLE hFile, LPDWORD lpEvtMask)
{
	(void)hFile;
	(void)lpEvtMask;
	return SerialUnsupported();
}

extern "C" BOOL WINAPI SetupComm(HANDLE hFile, DWORD dwInQueue, DWORD dwOutQueue)
{
	(void)hFile;
	(void)dwInQueue;
	(void)dwOutQueue;
	return SerialUnsupported();
}

extern "C" BOOL WINAPI PurgeComm(HANDLE hFile, DWORD dwFlags)
{
	(void)hFile;
	(void)dwFlags;
	return SerialUnsupported();
}

extern "C" BOOL WINAPI GetCommTimeouts(HANDLE hFile, LPCOMMTIMEOUTS lpCommTimeouts)
{
	(void)hFile;
	(void)lpCommTimeouts;
	return SerialUnsupported();
}

extern "C" BOOL WINAPI SetCommTimeouts(HANDLE hFile, LPCOMMTIMEOUTS lpCommTimeouts)
{
	(void)hFile;
	(void)lpCommTimeouts;
	return SerialUnsupported();
}

extern "C" BOOL WINAPI WaitCommEvent(HANDLE hFile, LPDWORD lpEvtMask, LPOVERLAPPED lpOverlapped)
{
	(void)hFile;
	(void)lpEvtMask;
	(void)lpOverlapped;
	return SerialUnsupported();
}

extern "C" BOOL WINAPI EscapeCommFunction(HANDLE hFile, DWORD dwFunc)
{
	(void)hFile;
	(void)dwFunc;
	return SerialUnsupported();
}
