// Internal kernel object model behind the kernel32 compat layer. Not visible to decomp code.
//
// A HANDLE is a pointer to a refcounted KernelObject. Every waitable object (events, threads) keeps
// a `signaled` flag, and all flags are guarded by one process-wide mutex with one condition variable.
// That keeps WaitForMultipleObjects (any and all) simple and correct; the game does not wait on
// enough objects for the single lock to matter.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>
#include <time.h>

#include "winbase_compat.h"

namespace bw1
{

enum class ObjectKind : uint8_t
{
	Event,
	Thread,
	File,
	Find,
};

class KernelObject
{
public:
	KernelObject(ObjectKind kind, bool signaled, bool autoReset);
	virtual ~KernelObject() = default;
	KernelObject(const KernelObject&) = delete;
	KernelObject& operator=(const KernelObject&) = delete;

	ObjectKind Kind() const { return kind_; }
	void AddRef() { refs_.fetch_add(1, std::memory_order_relaxed); }
	void Release()
	{
		if (refs_.fetch_sub(1, std::memory_order_acq_rel) == 1)
		{
			delete this;
		}
	}

	// Wait state. Read and written only while holding KernelMutex().
	bool signaled;
	// An auto-reset object loses its signal when a wait is satisfied by it.
	const bool autoReset;

private:
	const ObjectKind kind_;
	std::atomic<int> refs_{1};
};

class EventObject : public KernelObject
{
public:
	EventObject(bool manualReset, bool initiallySet) : KernelObject(ObjectKind::Event, initiallySet, !manualReset) {}
};

class ThreadObject : public KernelObject
{
public:
	explicit ThreadObject(DWORD threadId);
	const DWORD id;
	// Guarded by KernelMutex(); STILL_ACTIVE until the thread finishes.
	DWORD exitCode = STILL_ACTIVE;
};

class FileObject : public KernelObject
{
public:
	explicit FileObject(int descriptor);
	~FileObject() override;
	const int fd;
};

// A find handle owns the matching names that are still to come, last one first.
class FindObject : public KernelObject
{
public:
	FindObject(std::vector<std::string> names, std::string directory);
	std::vector<std::string> names;
	const std::string directory; // translated host path of the directory
};

// The object behind h if it has the given kind. Otherwise sets ERROR_INVALID_HANDLE and returns null.
KernelObject* ObjectOfKind(HANDLE h, ObjectKind kind);
HANDLE ToHandle(KernelObject* object);

// Converts a POSIX errno into the closest Win32 error code and stores it as the last error.
void SetLastErrorFromErrno(int err);

// FILETIME (100 ns ticks since 1601-01-01 UTC) for a Unix time.
FILETIME FileTimeFromUnix(time_t seconds, long nanoseconds);

// Lock and condition variable guarding every KernelObject's `signaled` flag.
std::mutex& KernelMutex();
std::condition_variable& KernelCondition();
void SetObjectSignaled(KernelObject* object, bool signaled);

// WaitForMultipleObjects semantics. Returns WAIT_OBJECT_0 + index, WAIT_TIMEOUT or WAIT_FAILED.
DWORD WaitForObjects(DWORD count, const HANDLE* handles, bool waitAll, DWORD milliseconds);

// Threads. StartThread runs body on a new detached pthread and returns a waitable handle (signalled
// when body returns or ExitCurrentThread is called), or nullptr with the last error set.
HANDLE StartThread(std::function<DWORD()> body, unsigned int stackSize);
DWORD CurrentThreadId();
// In a frame replay, sleeps on its clock and returns true.
bool ReplaySleep(DWORD milliseconds);
// In a frame replay the threads other than the first take turns. Each names the time at which it wants
// the next one, which may change while it waits. This gives up the calling thread's turn until then.
void ReplayWorkerUntil(std::function<uint64_t()> due);
// The earliest of these times, and that thread's turn. Only for the game's first thread.
uint64_t ReplayWorkerDue();
void RunReplayWorker();
// When the multimedia timer whose callback is running was due in a frame replay, and when it is next.
std::pair<uint64_t, uint64_t> ReplayTimerDue();
// Records the exit code of the calling thread and signals its handle. Idempotent.
void FinishCurrentThread(DWORD exitCode);
// Finishes the calling thread and ends it. Never returns.
[[noreturn]] void ExitCurrentThread(DWORD exitCode);

// Wraps an existing POSIX descriptor in a file HANDLE. The handle closes the descriptor when released.
HANDLE WrapFileDescriptor(int fd);

// The command line the process was started with (compat/src/process.cpp).
extern std::string g_commandLine;

} // namespace bw1
