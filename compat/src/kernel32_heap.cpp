// kernel32: heaps, global memory blocks, and the memory and processor queries.
//
// Heap and global blocks are plain malloc blocks. A global handle is the block's address, and
// GlobalLock returns it unchanged. Blocks never move, so the "movable" flags are accepted and
// ignored, and GlobalUnlock always reports that the block is not locked.
#include <malloc/malloc.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>

#include "kernel_object.h"

namespace
{

// Tags for heap handles. The process heap is a static tag; HeapCreate allocates one per heap.
char g_processHeapTag;

void* AllocateBlock(DWORD flags, size_t bytes)
{
	size_t size = bytes != 0 ? bytes : 1;
	return (flags & HEAP_ZERO_MEMORY) ? calloc(1, size) : malloc(size);
}

// Reallocates a block. When the block grows and zeroing was requested, the new tail is cleared.
void* ReallocateBlock(void* block, DWORD flags, size_t bytes)
{
	size_t oldSize = block != nullptr ? malloc_size(block) : 0;
	size_t size = bytes != 0 ? bytes : 1;
	void* result = realloc(block, size);
	if (result != nullptr && (flags & HEAP_ZERO_MEMORY) && size > oldSize)
	{
		memset(static_cast<char*>(result) + oldSize, 0, size - oldSize);
	}
	return result;
}

} // namespace

/* ---------------------------------------------------------------------------------------------
 * Heaps
 * ------------------------------------------------------------------------------------------- */

extern "C" HANDLE WINAPI GetProcessHeap(void)
{
	return &g_processHeapTag;
}

extern "C" HANDLE WINAPI HeapCreate(DWORD flOptions, SIZE_T dwInitialSize, SIZE_T dwMaximumSize)
{
	(void)flOptions;
	(void)dwInitialSize;
	(void)dwMaximumSize;
	return new char;
}

// Blocks allocated from a private heap are not tracked, so they cannot be freed with the heap.
extern "C" BOOL WINAPI HeapDestroy(HANDLE hHeap)
{
	if (hHeap == &g_processHeapTag)
	{
		SetLastError(ERROR_INVALID_HANDLE);
		return FALSE;
	}
	BW1_UNIMPLEMENTED("HeapDestroy: blocks of a private heap are not tracked, so they cannot be released");
}

extern "C" LPVOID WINAPI HeapAlloc(HANDLE hHeap, DWORD dwFlags, SIZE_T dwBytes)
{
	(void)hHeap;
	void* block = AllocateBlock(dwFlags, dwBytes);
	if (block == nullptr)
	{
		SetLastError(ERROR_NOT_ENOUGH_MEMORY);
	}
	return block;
}

extern "C" LPVOID WINAPI HeapReAlloc(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem, SIZE_T dwBytes)
{
	(void)hHeap;
	if (dwFlags & HEAP_REALLOC_IN_PLACE_ONLY)
	{
		BW1_UNIMPLEMENTED("HeapReAlloc with HEAP_REALLOC_IN_PLACE_ONLY");
	}
	if (lpMem == nullptr)
	{
		return AllocateBlock(dwFlags, dwBytes);
	}
	void* block = ReallocateBlock(lpMem, dwFlags, dwBytes);
	if (block == nullptr)
	{
		SetLastError(ERROR_NOT_ENOUGH_MEMORY);
	}
	return block;
}

extern "C" BOOL WINAPI HeapFree(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem)
{
	(void)hHeap;
	(void)dwFlags;
	free(lpMem);
	return TRUE;
}

extern "C" SIZE_T WINAPI HeapSize(HANDLE hHeap, DWORD dwFlags, LPCVOID lpMem)
{
	(void)hHeap;
	(void)dwFlags;
	return lpMem != nullptr ? malloc_size(lpMem) : 0;
}

/* ---------------------------------------------------------------------------------------------
 * Global memory. Only the fixed-block subset is meaningful here; see the comment at the top.
 * ------------------------------------------------------------------------------------------- */

extern "C" HGLOBAL WINAPI GlobalAlloc(UINT uFlags, SIZE_T dwBytes)
{
	void* block = AllocateBlock((uFlags & GMEM_ZEROINIT) ? HEAP_ZERO_MEMORY : 0, dwBytes);
	if (block == nullptr)
	{
		SetLastError(ERROR_NOT_ENOUGH_MEMORY);
	}
	return block;
}

extern "C" HGLOBAL WINAPI GlobalReAlloc(HGLOBAL hMem, SIZE_T dwBytes, UINT uFlags)
{
	if (uFlags & GMEM_MODIFY)
	{
		BW1_UNIMPLEMENTED("GlobalReAlloc with GMEM_MODIFY");
	}
	void* block = ReallocateBlock(hMem, (uFlags & GMEM_ZEROINIT) ? HEAP_ZERO_MEMORY : 0, dwBytes);
	if (block == nullptr)
	{
		SetLastError(ERROR_NOT_ENOUGH_MEMORY);
	}
	return block;
}

extern "C" SIZE_T WINAPI GlobalSize(HGLOBAL hMem)
{
	return hMem != nullptr ? malloc_size(hMem) : 0;
}

extern "C" LPVOID WINAPI GlobalLock(HGLOBAL hMem)
{
	return hMem;
}

extern "C" BOOL WINAPI GlobalUnlock(HGLOBAL hMem)
{
	(void)hMem;
	// The block was never locked, so the lock count is zero: FALSE with NO_ERROR, as in Win32.
	SetLastError(NO_ERROR);
	return FALSE;
}

extern "C" HGLOBAL WINAPI GlobalFree(HGLOBAL hMem)
{
	free(hMem);
	return nullptr;
}

/* ---------------------------------------------------------------------------------------------
 * Memory and processor queries
 * ------------------------------------------------------------------------------------------- */

// Reports 512 MB of physical memory, so the game's memory-dependent settings stay within the
// 32-bit fields it stores them in.
extern "C" void WINAPI GlobalMemoryStatus(LPMEMORYSTATUS lpBuffer)
{
	const SIZE_T mb = 1024 * 1024;
	lpBuffer->dwLength = sizeof(MEMORYSTATUS);
	lpBuffer->dwMemoryLoad = 50;
	lpBuffer->dwTotalPhys = 512 * mb;
	lpBuffer->dwAvailPhys = 256 * mb;
	lpBuffer->dwTotalPageFile = 1024 * mb;
	lpBuffer->dwAvailPageFile = 512 * mb;
	lpBuffer->dwTotalVirtual = 2048 * mb;
	lpBuffer->dwAvailVirtual = 1024 * mb;
}

// One processor, the page size of this host, and a 64 KB allocation granularity as on Windows.
extern "C" void WINAPI GetSystemInfo(LPSYSTEM_INFO lpSystemInfo)
{
	memset(lpSystemInfo, 0, sizeof(*lpSystemInfo));
	lpSystemInfo->wProcessorArchitecture = PROCESSOR_ARCHITECTURE_INTEL;
	lpSystemInfo->dwPageSize = static_cast<DWORD>(getpagesize());
	lpSystemInfo->lpMinimumApplicationAddress = reinterpret_cast<LPVOID>(static_cast<uintptr_t>(0x10000));
	lpSystemInfo->lpMaximumApplicationAddress = reinterpret_cast<LPVOID>(static_cast<uintptr_t>(0x7FFFFFFEFFFFull));
	lpSystemInfo->dwActiveProcessorMask = 1;
	lpSystemInfo->dwNumberOfProcessors = 1;
	lpSystemInfo->dwProcessorType = PROCESSOR_INTEL_PENTIUM;
	lpSystemInfo->dwAllocationGranularity = 65536;
	lpSystemInfo->wProcessorLevel = 5;
	lpSystemInfo->wProcessorRevision = 0;
}
