// kernel32: files, directories, path translation and find handles.
//
// Game paths use backslashes and drive letters. TranslatePath maps them onto the host file system;
// every path-taking call goes through it, so the game's spelling and the file's real spelling can
// differ in case.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <limits.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>

#include "kernel_object.h"
#include "platform.h"

namespace bw1
{
namespace
{

// Name of the entry in dir that equals name ignoring case, or "" if there is none.
std::string FindEntryIgnoringCase(const std::string& dir, const std::string& name)
{
	DIR* stream = opendir(dir.empty() ? "." : dir.c_str());
	if (stream == nullptr)
	{
		return std::string();
	}
	std::string found;
	while (struct dirent* entry = readdir(stream))
	{
		if (strcasecmp(entry->d_name, name.c_str()) == 0)
		{
			found = entry->d_name;
			break;
		}
	}
	closedir(stream);
	return found;
}

std::string JoinPath(const std::string& dir, const std::string& name)
{
	if (dir.empty() || dir.back() == '/')
	{
		return dir + name;
	}
	return dir + "/" + name;
}

DWORD AttributesOf(const struct stat& st)
{
	DWORD attributes = 0;
	if (S_ISDIR(st.st_mode))
	{
		attributes |= FILE_ATTRIBUTE_DIRECTORY;
	}
	if ((st.st_mode & S_IWUSR) == 0)
	{
		attributes |= FILE_ATTRIBUTE_READONLY;
	}
	return attributes != 0 ? attributes : FILE_ATTRIBUTE_NORMAL;
}

// Attributes that have no host equivalent (hidden, system, archive...) are accepted and not stored.
void FillFindData(WIN32_FIND_DATAA* data, const std::string& path, const char* name)
{
	memset(data, 0, sizeof(*data));
	struct stat st;
	if (stat(path.c_str(), &st) != 0 && lstat(path.c_str(), &st) != 0)
	{
		memset(&st, 0, sizeof(st));
		st.st_mode = S_IFREG | S_IWUSR;
	}
	data->dwFileAttributes = AttributesOf(st);
	data->ftCreationTime = FileTimeFromUnix(st.st_birthtimespec.tv_sec, st.st_birthtimespec.tv_nsec);
	data->ftLastAccessTime = FileTimeFromUnix(st.st_atimespec.tv_sec, st.st_atimespec.tv_nsec);
	data->ftLastWriteTime = FileTimeFromUnix(st.st_mtimespec.tv_sec, st.st_mtimespec.tv_nsec);
	data->nFileSizeHigh = static_cast<DWORD>(static_cast<uint64_t>(st.st_size) >> 32);
	data->nFileSizeLow = static_cast<DWORD>(static_cast<uint64_t>(st.st_size));
	strncpy(data->cFileName, name, sizeof(data->cFileName) - 1);
}

// NTFS lists a directory by upper-case name. The game shows and numbers files in the order it finds them.
bool ListedAfter(const std::string& a, const std::string& b)
{
	return std::lexicographical_compare(b.begin(), b.end(), a.begin(), a.end(), [](unsigned char x, unsigned char y) {
		return toupper(x) < toupper(y);
	});
}

// The next name that the find has left, if any.
bool NextMatch(FindObject* find, WIN32_FIND_DATAA* data)
{
	if (find->names.empty())
	{
		return false;
	}
	FillFindData(data, JoinPath(find->directory, find->names.back()), find->names.back().c_str());
	find->names.pop_back();
	return true;
}

// MS-DOS device names cannot be created as files; CreateFile on them must not create host files.
bool IsDeviceName(const char* path)
{
	std::string name = path;
	size_t sep = name.find_last_of("\\/:");
	if (sep != std::string::npos)
	{
		name = name.substr(sep + 1);
	}
	size_t dot = name.find('.');
	if (dot != std::string::npos)
	{
		name.resize(dot);
	}
	for (char& c : name)
	{
		c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
	}
	if (name == "CON" || name == "PRN" || name == "AUX" || name == "NUL")
	{
		return true;
	}
	return name.size() == 4 && (name.compare(0, 3, "COM") == 0 || name.compare(0, 3, "LPT") == 0) &&
	       name[3] >= '1' && name[3] <= '9';
}

} // namespace

std::string TranslatePath(const char* path)
{
	std::string input = path != nullptr ? path : "";
	size_t start = (input.size() >= 2 && isalpha(static_cast<unsigned char>(input[0])) && input[1] == ':') ? 2 : 0;
	std::string spelled = input.substr(start);
	for (char& c : spelled)
	{
		if (c == '\\')
		{
			c = '/';
		}
	}
	const bool absolute = !spelled.empty() && spelled[0] == '/';
	const bool trailingSlash = !spelled.empty() && spelled.back() == '/';

	std::string out = absolute ? "/" : "";
	size_t pos = 0;
	while (pos < spelled.size())
	{
		size_t slash = spelled.find('/', pos);
		if (slash == std::string::npos)
		{
			slash = spelled.size();
		}
		std::string component = spelled.substr(pos, slash - pos);
		pos = slash + 1;
		if (component.empty() || component == ".")
		{
			continue;
		}

		std::string candidate = JoinPath(out, component);
		if (access(candidate.c_str(), F_OK) != 0)
		{
			std::string found = FindEntryIgnoringCase(out, component);
			if (!found.empty())
			{
				candidate = JoinPath(out, found);
			}
			// Otherwise keep the spelling as given: the caller may be creating the file.
		}
		out = candidate;
	}

	if (out.empty())
	{
		return ".";
	}
	if (trailingSlash && out.back() != '/')
	{
		out += '/';
	}
	return out;
}

FileObject::FileObject(int descriptor) : KernelObject(ObjectKind::File, true, false), fd(descriptor) {}

FileObject::~FileObject()
{
	close(fd);
}

FindObject::FindObject(std::vector<std::string> matches, std::string dirPath)
	: KernelObject(ObjectKind::Find, true, false), names(std::move(matches)), directory(std::move(dirPath))
{
}

HANDLE WrapFileDescriptor(int fd)
{
	return ToHandle(new FileObject(fd));
}

} // namespace bw1

using namespace bw1;

/* ---------------------------------------------------------------------------------------------
 * File handles
 * ------------------------------------------------------------------------------------------- */

extern "C" HANDLE WINAPI CreateFileA(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                                     LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition,
                                     DWORD dwFlagsAndAttributes, HANDLE hTemplateFile)
{
	(void)dwShareMode;
	(void)lpSecurityAttributes;
	if (hTemplateFile != nullptr)
	{
		BW1_UNIMPLEMENTED("CreateFileA with a template file");
	}
	if (dwFlagsAndAttributes & (FILE_FLAG_OVERLAPPED | FILE_FLAG_DELETE_ON_CLOSE))
	{
		BW1_UNIMPLEMENTED("CreateFileA with FILE_FLAG_OVERLAPPED or FILE_FLAG_DELETE_ON_CLOSE");
	}
	if (lpFileName == nullptr)
	{
		SetLastError(ERROR_INVALID_NAME);
		return INVALID_HANDLE_VALUE;
	}
	if (IsDeviceName(lpFileName))
	{
		SetLastError(ERROR_FILE_NOT_FOUND);
		return INVALID_HANDLE_VALUE;
	}

	const bool wantRead = (dwDesiredAccess & GENERIC_READ) != 0;
	const bool wantWrite = (dwDesiredAccess & GENERIC_WRITE) != 0;
	int flags = wantRead && wantWrite ? O_RDWR : (wantWrite ? O_WRONLY : O_RDONLY);

	std::string path = TranslatePath(lpFileName);
	const bool existed = access(path.c_str(), F_OK) == 0;
	DWORD notice = 0;
	switch (dwCreationDisposition)
	{
		case CREATE_NEW:
			flags |= O_CREAT | O_EXCL;
			break;
		case CREATE_ALWAYS:
			flags |= O_CREAT | O_TRUNC;
			notice = existed ? ERROR_ALREADY_EXISTS : 0;
			break;
		case OPEN_EXISTING:
			break;
		case OPEN_ALWAYS:
			flags |= O_CREAT;
			notice = existed ? ERROR_ALREADY_EXISTS : 0;
			break;
		case TRUNCATE_EXISTING:
			flags |= O_TRUNC;
			break;
		default:
			SetLastError(ERROR_INVALID_PARAMETER);
			return INVALID_HANDLE_VALUE;
	}

	int fd = open(path.c_str(), flags, 0666);
	if (fd < 0)
	{
		SetLastErrorFromErrno(errno);
		return INVALID_HANDLE_VALUE;
	}
	SetLastError(notice);
	return WrapFileDescriptor(fd);
}

extern "C" BOOL WINAPI ReadFile(HANDLE hFile, LPVOID lpBuffer, DWORD nNumberOfBytesToRead, LPDWORD lpNumberOfBytesRead,
                                LPOVERLAPPED lpOverlapped)
{
	if (lpOverlapped != nullptr)
	{
		BW1_UNIMPLEMENTED("ReadFile with an OVERLAPPED structure");
	}
	KernelObject* object = ObjectOfKind(hFile, ObjectKind::File);
	if (object == nullptr)
	{
		if (lpNumberOfBytesRead != nullptr)
		{
			*lpNumberOfBytesRead = 0;
		}
		return FALSE;
	}
	const int fd = static_cast<FileObject*>(object)->fd;
	char* out = static_cast<char*>(lpBuffer);
	DWORD total = 0;
	while (total < nNumberOfBytesToRead)
	{
		ssize_t n = read(fd, out + total, nNumberOfBytesToRead - total);
		if (n < 0)
		{
			if (errno == EINTR)
			{
				continue;
			}
			SetLastErrorFromErrno(errno);
			if (lpNumberOfBytesRead != nullptr)
			{
				*lpNumberOfBytesRead = 0;
			}
			return FALSE;
		}
		if (n == 0)
		{
			break; // end of file
		}
		total += static_cast<DWORD>(n);
	}
	if (lpNumberOfBytesRead != nullptr)
	{
		*lpNumberOfBytesRead = total;
	}
	return TRUE;
}

extern "C" BOOL WINAPI WriteFile(HANDLE hFile, const VOID* lpBuffer, DWORD nNumberOfBytesToWrite,
                                 LPDWORD lpNumberOfBytesWritten, LPOVERLAPPED lpOverlapped)
{
	if (lpOverlapped != nullptr)
	{
		BW1_UNIMPLEMENTED("WriteFile with an OVERLAPPED structure");
	}
	KernelObject* object = ObjectOfKind(hFile, ObjectKind::File);
	if (object == nullptr)
	{
		if (lpNumberOfBytesWritten != nullptr)
		{
			*lpNumberOfBytesWritten = 0;
		}
		return FALSE;
	}
	const int fd = static_cast<FileObject*>(object)->fd;
	const char* in = static_cast<const char*>(lpBuffer);
	DWORD total = 0;
	while (total < nNumberOfBytesToWrite)
	{
		ssize_t n = write(fd, in + total, nNumberOfBytesToWrite - total);
		if (n < 0)
		{
			if (errno == EINTR)
			{
				continue;
			}
			SetLastErrorFromErrno(errno);
			break;
		}
		total += static_cast<DWORD>(n);
	}
	if (lpNumberOfBytesWritten != nullptr)
	{
		*lpNumberOfBytesWritten = total;
	}
	return total == nNumberOfBytesToWrite ? TRUE : FALSE;
}

extern "C" DWORD WINAPI SetFilePointer(HANDLE hFile, LONG lDistanceToMove, PLONG lpDistanceToMoveHigh, DWORD dwMoveMethod)
{
	KernelObject* object = ObjectOfKind(hFile, ObjectKind::File);
	if (object == nullptr)
	{
		return INVALID_SET_FILE_POINTER;
	}
	int whence;
	switch (dwMoveMethod)
	{
		case FILE_BEGIN: whence = SEEK_SET; break;
		case FILE_CURRENT: whence = SEEK_CUR; break;
		case FILE_END: whence = SEEK_END; break;
		default:
			SetLastError(ERROR_INVALID_PARAMETER);
			return INVALID_SET_FILE_POINTER;
	}
	int64_t distance = lDistanceToMove;
	if (lpDistanceToMoveHigh != nullptr)
	{
		distance = static_cast<int64_t>((static_cast<uint64_t>(static_cast<int64_t>(*lpDistanceToMoveHigh)) << 32) |
		                                static_cast<uint32_t>(lDistanceToMove));
	}
	off_t position = lseek(static_cast<FileObject*>(object)->fd, static_cast<off_t>(distance), whence);
	if (position < 0)
	{
		SetLastErrorFromErrno(errno);
		return INVALID_SET_FILE_POINTER;
	}
	if (lpDistanceToMoveHigh != nullptr)
	{
		*lpDistanceToMoveHigh = static_cast<LONG>(static_cast<int64_t>(position) >> 32);
	}
	return static_cast<DWORD>(static_cast<uint64_t>(position));
}

extern "C" BOOL WINAPI SetEndOfFile(HANDLE hFile)
{
	KernelObject* object = ObjectOfKind(hFile, ObjectKind::File);
	if (object == nullptr)
	{
		return FALSE;
	}
	const int fd = static_cast<FileObject*>(object)->fd;
	off_t position = lseek(fd, 0, SEEK_CUR);
	if (position < 0 || ftruncate(fd, position) != 0)
	{
		SetLastErrorFromErrno(errno);
		return FALSE;
	}
	return TRUE;
}

extern "C" DWORD WINAPI GetFileSize(HANDLE hFile, LPDWORD lpFileSizeHigh)
{
	KernelObject* object = ObjectOfKind(hFile, ObjectKind::File);
	struct stat st;
	if (object == nullptr || fstat(static_cast<FileObject*>(object)->fd, &st) != 0)
	{
		if (object != nullptr)
		{
			SetLastErrorFromErrno(errno);
		}
		return INVALID_FILE_SIZE;
	}
	if (lpFileSizeHigh != nullptr)
	{
		*lpFileSizeHigh = static_cast<DWORD>(static_cast<uint64_t>(st.st_size) >> 32);
	}
	return static_cast<DWORD>(static_cast<uint64_t>(st.st_size));
}

extern "C" BOOL WINAPI GetFileInformationByHandle(HANDLE hFile, LPBY_HANDLE_FILE_INFORMATION lpFileInformation)
{
	KernelObject* object = ObjectOfKind(hFile, ObjectKind::File);
	struct stat st;
	if (object == nullptr)
	{
		return FALSE;
	}
	if (fstat(static_cast<FileObject*>(object)->fd, &st) != 0)
	{
		SetLastErrorFromErrno(errno);
		return FALSE;
	}
	lpFileInformation->dwFileAttributes = AttributesOf(st);
	lpFileInformation->ftCreationTime = FileTimeFromUnix(st.st_birthtimespec.tv_sec, st.st_birthtimespec.tv_nsec);
	lpFileInformation->ftLastAccessTime = FileTimeFromUnix(st.st_atimespec.tv_sec, st.st_atimespec.tv_nsec);
	lpFileInformation->ftLastWriteTime = FileTimeFromUnix(st.st_mtimespec.tv_sec, st.st_mtimespec.tv_nsec);
	lpFileInformation->dwVolumeSerialNumber = static_cast<DWORD>(st.st_dev);
	lpFileInformation->nFileSizeHigh = static_cast<DWORD>(static_cast<uint64_t>(st.st_size) >> 32);
	lpFileInformation->nFileSizeLow = static_cast<DWORD>(static_cast<uint64_t>(st.st_size));
	lpFileInformation->nNumberOfLinks = static_cast<DWORD>(st.st_nlink);
	lpFileInformation->nFileIndexHigh = static_cast<DWORD>(static_cast<uint64_t>(st.st_ino) >> 32);
	lpFileInformation->nFileIndexLow = static_cast<DWORD>(static_cast<uint64_t>(st.st_ino));
	return TRUE;
}

/* ---------------------------------------------------------------------------------------------
 * Path-based file operations
 * ------------------------------------------------------------------------------------------- */

extern "C" DWORD WINAPI GetFileAttributesA(LPCSTR lpFileName)
{
	struct stat st;
	if (stat(TranslatePath(lpFileName).c_str(), &st) != 0)
	{
		SetLastErrorFromErrno(errno);
		return INVALID_FILE_ATTRIBUTES;
	}
	return AttributesOf(st);
}

// Only the read-only bit has a host equivalent (the owner write bit). The others are accepted.
extern "C" BOOL WINAPI SetFileAttributesA(LPCSTR lpFileName, DWORD dwFileAttributes)
{
	std::string path = TranslatePath(lpFileName);
	struct stat st;
	if (stat(path.c_str(), &st) != 0)
	{
		SetLastErrorFromErrno(errno);
		return FALSE;
	}
	mode_t mode = st.st_mode & 07777;
	mode = (dwFileAttributes & FILE_ATTRIBUTE_READONLY) ? (mode & ~(S_IWUSR | S_IWGRP | S_IWOTH)) : (mode | S_IWUSR);
	if (chmod(path.c_str(), mode) != 0)
	{
		SetLastErrorFromErrno(errno);
		return FALSE;
	}
	return TRUE;
}

extern "C" BOOL WINAPI DeleteFileA(LPCSTR lpFileName)
{
	if (unlink(TranslatePath(lpFileName).c_str()) != 0)
	{
		SetLastErrorFromErrno(errno);
		return FALSE;
	}
	return TRUE;
}

extern "C" BOOL WINAPI MoveFileA(LPCSTR lpExistingFileName, LPCSTR lpNewFileName)
{
	std::string from = TranslatePath(lpExistingFileName);
	std::string to = TranslatePath(lpNewFileName);
	if (access(to.c_str(), F_OK) == 0)
	{
		SetLastError(ERROR_ALREADY_EXISTS);
		return FALSE;
	}
	if (rename(from.c_str(), to.c_str()) != 0)
	{
		SetLastErrorFromErrno(errno);
		return FALSE;
	}
	return TRUE;
}

extern "C" BOOL WINAPI CopyFileA(LPCSTR lpExistingFileName, LPCSTR lpNewFileName, BOOL bFailIfExists)
{
	std::string from = TranslatePath(lpExistingFileName);
	std::string to = TranslatePath(lpNewFileName);
	int in = open(from.c_str(), O_RDONLY);
	if (in < 0)
	{
		SetLastErrorFromErrno(errno);
		return FALSE;
	}
	int out = open(to.c_str(), O_WRONLY | O_CREAT | (bFailIfExists ? O_EXCL : O_TRUNC), 0666);
	if (out < 0)
	{
		SetLastErrorFromErrno(errno);
		close(in);
		return FALSE;
	}
	char buffer[65536];
	BOOL ok = TRUE;
	for (;;)
	{
		ssize_t n = read(in, buffer, sizeof(buffer));
		if (n <= 0)
		{
			ok = n == 0 ? TRUE : FALSE;
			if (n < 0)
			{
				SetLastErrorFromErrno(errno);
			}
			break;
		}
		for (ssize_t done = 0; done < n;)
		{
			ssize_t w = write(out, buffer + done, static_cast<size_t>(n - done));
			if (w < 0)
			{
				SetLastErrorFromErrno(errno);
				ok = FALSE;
				break;
			}
			done += w;
		}
		if (!ok)
		{
			break;
		}
	}
	close(in);
	close(out);
	return ok;
}

extern "C" BOOL WINAPI CreateDirectoryA(LPCSTR lpPathName, LPSECURITY_ATTRIBUTES lpSecurityAttributes)
{
	(void)lpSecurityAttributes;
	if (mkdir(TranslatePath(lpPathName).c_str(), 0777) != 0)
	{
		SetLastError(errno == EEXIST ? ERROR_ALREADY_EXISTS : 0);
		if (errno != EEXIST)
		{
			SetLastErrorFromErrno(errno);
		}
		return FALSE;
	}
	return TRUE;
}

extern "C" BOOL WINAPI RemoveDirectoryA(LPCSTR lpPathName)
{
	if (rmdir(TranslatePath(lpPathName).c_str()) != 0)
	{
		SetLastErrorFromErrno(errno);
		return FALSE;
	}
	return TRUE;
}

extern "C" DWORD WINAPI GetCurrentDirectoryA(DWORD nBufferLength, LPSTR lpBuffer)
{
	char cwd[PATH_MAX];
	if (getcwd(cwd, sizeof(cwd)) == nullptr)
	{
		SetLastErrorFromErrno(errno);
		return 0;
	}
	// The host path is returned as is; TranslatePath accepts it, so callers can pass it back in.
	DWORD length = static_cast<DWORD>(strlen(cwd));
	if (nBufferLength <= length)
	{
		return length + 1;
	}
	memcpy(lpBuffer, cwd, length + 1);
	return length;
}

extern "C" BOOL WINAPI SetCurrentDirectoryA(LPCSTR lpPathName)
{
	if (chdir(TranslatePath(lpPathName).c_str()) != 0)
	{
		SetLastErrorFromErrno(errno);
		return FALSE;
	}
	return TRUE;
}

extern "C" DWORD WINAPI GetFullPathNameA(LPCSTR lpFileName, DWORD nBufferLength, LPSTR lpBuffer, LPSTR* lpFilePart)
{
	if (lpFileName == nullptr)
	{
		SetLastError(ERROR_INVALID_NAME);
		return 0;
	}
	std::string path = TranslatePath(lpFileName);
	if (path.empty() || path[0] != '/')
	{
		char cwd[PATH_MAX];
		if (getcwd(cwd, sizeof(cwd)) == nullptr)
		{
			SetLastErrorFromErrno(errno);
			return 0;
		}
		path = (path == "." || path.empty()) ? std::string(cwd) : JoinPath(cwd, path);
	}
	DWORD length = static_cast<DWORD>(path.size());
	if (nBufferLength <= length)
	{
		return length + 1;
	}
	memcpy(lpBuffer, path.c_str(), length + 1);
	if (lpFilePart != nullptr)
	{
		size_t slash = path.find_last_of('/');
		*lpFilePart = (slash == std::string::npos || slash + 1 == path.size()) ? nullptr : lpBuffer + slash + 1;
	}
	return length;
}

extern "C" DWORD WINAPI GetTempPathA(DWORD nBufferLength, LPSTR lpBuffer)
{
	const char* env = getenv("TMPDIR");
	std::string temp = (env != nullptr && *env != '\0') ? env : "/tmp";
	if (temp.back() != '/')
	{
		temp += '/';
	}
	DWORD length = static_cast<DWORD>(temp.size());
	if (nBufferLength <= length)
	{
		return length + 1;
	}
	memcpy(lpBuffer, temp.c_str(), length + 1);
	return length;
}

// Creates a zero-byte file "<prefix><hex unique>.tmp" in the directory, or only names one when
// uUnique is non-zero, as the Win32 function does.
extern "C" UINT WINAPI GetTempFileNameA(LPCSTR lpPathName, LPCSTR lpPrefixString, UINT uUnique, LPSTR lpTempFileName)
{
	std::string dir = lpPathName != nullptr ? lpPathName : "";
	if (!dir.empty() && dir.back() != '\\' && dir.back() != '/')
	{
		dir += '\\';
	}
	std::string prefix = lpPrefixString != nullptr ? lpPrefixString : "";
	prefix = prefix.substr(0, 3);

	char number[16];
	if (uUnique != 0)
	{
		snprintf(number, sizeof(number), "%04X", uUnique & 0xFFFF);
		std::string name = dir + prefix + number + ".tmp";
		memcpy(lpTempFileName, name.c_str(), name.size() + 1);
		return uUnique;
	}

	for (unsigned int attempt = 0; attempt < 0x10000; attempt++)
	{
		unsigned int value = (static_cast<unsigned int>(getpid()) + attempt) & 0xFFFF;
		if (value == 0)
		{
			continue;
		}
		snprintf(number, sizeof(number), "%04X", value);
		std::string name = dir + prefix + number + ".tmp";
		int fd = open(TranslatePath(name.c_str()).c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
		if (fd >= 0)
		{
			close(fd);
			memcpy(lpTempFileName, name.c_str(), name.size() + 1);
			return value;
		}
		if (errno != EEXIST)
		{
			SetLastErrorFromErrno(errno);
			return 0;
		}
	}
	SetLastError(ERROR_FILE_EXISTS);
	return 0;
}

extern "C" BOOL WINAPI GetDiskFreeSpaceA(LPCSTR lpRootPathName, LPDWORD lpSectorsPerCluster, LPDWORD lpBytesPerSector,
                                         LPDWORD lpNumberOfFreeClusters, LPDWORD lpTotalNumberOfClusters)
{
	struct statvfs vfs;
	if (statvfs(TranslatePath(lpRootPathName).c_str(), &vfs) != 0)
	{
		SetLastErrorFromErrno(errno);
		return FALSE;
	}
	// Reported in 512-byte sectors with one sector per cluster, so cluster counts are byte counts.
	const uint64_t frame = vfs.f_frsize;
	const uint64_t free = (static_cast<uint64_t>(vfs.f_bavail) * frame) / 512;
	const uint64_t total = (static_cast<uint64_t>(vfs.f_blocks) * frame) / 512;
	const DWORD cap = 0xFFFFFFFFu;
	if (lpSectorsPerCluster != nullptr)
	{
		*lpSectorsPerCluster = 1;
	}
	if (lpBytesPerSector != nullptr)
	{
		*lpBytesPerSector = 512;
	}
	if (lpNumberOfFreeClusters != nullptr)
	{
		*lpNumberOfFreeClusters = free > cap ? cap : static_cast<DWORD>(free);
	}
	if (lpTotalNumberOfClusters != nullptr)
	{
		*lpTotalNumberOfClusters = total > cap ? cap : static_cast<DWORD>(total);
	}
	return TRUE;
}

/* ---------------------------------------------------------------------------------------------
 * Find handles
 * ------------------------------------------------------------------------------------------- */

extern "C" HANDLE WINAPI FindFirstFileA(LPCSTR lpFileName, LPWIN32_FIND_DATAA lpFindFileData)
{
	if (lpFileName == nullptr)
	{
		SetLastError(ERROR_INVALID_NAME);
		return INVALID_HANDLE_VALUE;
	}
	std::string name = lpFileName;
	size_t sep = name.find_last_of("\\/");
	std::string directory = sep == std::string::npos ? "" : name.substr(0, sep);
	std::string pattern = sep == std::string::npos ? name : name.substr(sep + 1);
	if (pattern.empty())
	{
		SetLastError(ERROR_INVALID_NAME);
		return INVALID_HANDLE_VALUE;
	}
	if (pattern == "*.*")
	{
		// Win32 matches names without an extension too.
		pattern = "*";
	}

	std::string host = TranslatePath(directory.empty() ? "." : directory.c_str());
	DIR* stream = opendir(host.c_str());
	if (stream == nullptr)
	{
		SetLastError(ERROR_PATH_NOT_FOUND);
		return INVALID_HANDLE_VALUE;
	}
	std::vector<std::string> names;
	while (struct dirent* entry = readdir(stream))
	{
		if (fnmatch(pattern.c_str(), entry->d_name, FNM_CASEFOLD) == 0)
		{
			names.push_back(entry->d_name);
		}
	}
	closedir(stream);
	std::sort(names.begin(), names.end(), ListedAfter);
	FindObject* find = new FindObject(std::move(names), host);
	if (!NextMatch(find, lpFindFileData))
	{
		find->Release();
		SetLastError(ERROR_FILE_NOT_FOUND);
		return INVALID_HANDLE_VALUE;
	}
	return ToHandle(find);
}

extern "C" BOOL WINAPI FindNextFileA(HANDLE hFindFile, LPWIN32_FIND_DATAA lpFindFileData)
{
	KernelObject* object = ObjectOfKind(hFindFile, ObjectKind::Find);
	if (object == nullptr)
	{
		return FALSE;
	}
	if (!NextMatch(static_cast<FindObject*>(object), lpFindFileData))
	{
		SetLastError(ERROR_NO_MORE_FILES);
		return FALSE;
	}
	return TRUE;
}

extern "C" BOOL WINAPI FindClose(HANDLE hFindFile)
{
	KernelObject* object = ObjectOfKind(hFindFile, ObjectKind::Find);
	if (object == nullptr)
	{
		return FALSE;
	}
	object->Release();
	return TRUE;
}
