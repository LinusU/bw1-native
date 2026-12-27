// kernel32: critical sections, events, waits, thread handles and thread-local storage.
#include <pthread.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#include "frame_replay.h"
#include "immortal.h"
#include "kernel_object.h"

namespace bw1
{
namespace
{

// Immortal: the game's threads are still waiting on these when exit() runs static destructors.
Immortal<std::mutex> g_kernelMutexStorage;
Immortal<std::condition_variable> g_kernelConditionStorage;
std::mutex& g_kernelMutex = g_kernelMutexStorage.get();
std::condition_variable& g_kernelCondition = g_kernelConditionStorage.get();

std::atomic<DWORD> g_nextThreadId{1000};
thread_local ThreadObject* t_currentThread = nullptr;
thread_local DWORD t_threadId = 0;

// Only in replay mode, run all other threads cooperatively: the game's music
// worker (script-visible marker callbacks) and mouse poller, the multimedia
// timers and the mixer. They normally wake on wall time. Each gets its turn at
// its deadline on the replay's clock, or once what it waits for is signalled,
// and runs until its next blocking call. All state uses the kernel mutex.
struct ReplayWorker
{
	std::function<uint64_t()> due = [] { return uint64_t(0); };
	bool running = false;
};

using Workers = std::map<DWORD, ReplayWorker>;
Immortal<Workers> g_replayWorkers;

uint64_t DeadlineIn(DWORD milliseconds)
{
	return milliseconds == INFINITE ? UINT64_MAX : FrameReplay::Get()->Nanoseconds() + milliseconds * 1000000ull;
}

// Sleep ends on a tick of the system timer, a wait's timeout doesn't.
uint64_t SleepDeadline(DWORD milliseconds)
{
	const uint64_t tick = 10000000;
	// The thread was woken by such a tick itself and has run for a moment since, so an exact number of
	// ticks is never enough.
	return milliseconds == INFINITE ? UINT64_MAX : (DeadlineIn(milliseconds) / tick + 1) * tick;
}

void YieldWorker(std::unique_lock<std::mutex>& lock, std::function<uint64_t()> due)
{
	auto& worker = g_replayWorkers.get().at(t_threadId);
	worker.due = std::move(due);
	worker.running = false;
	g_kernelCondition.notify_all();
	g_kernelCondition.wait(lock, [&] { return worker.running; });
}

// How many of them wait for a critical section.
int g_sectionWaiters = 0;

struct ThreadStart
{
	ThreadObject* object;
	std::function<DWORD()>* body;
};

void* ThreadMain(void* param)
{
	ThreadStart* start = static_cast<ThreadStart*>(param);
	ThreadObject* object = start->object;
	std::function<DWORD()>* body = start->body;
	delete start;

	t_currentThread = object;
	t_threadId = object->id;
	if (FrameReplay::Get())
	{
		std::unique_lock<std::mutex> lock(g_kernelMutex);
		g_kernelCondition.wait(lock, [] { return g_replayWorkers.get().at(t_threadId).running; });
	}
	DWORD exitCode = (*body)();
	delete body;
	FinishCurrentThread(exitCode);
	return nullptr;
}

// CRITICAL_SECTION::DebugInfo holds the recursive mutex. Created on first use if the section was
// never initialised, under the kernel lock so two threads cannot both create it.
std::recursive_mutex* MutexOf(LPCRITICAL_SECTION section)
{
	if (section->DebugInfo == nullptr)
	{
		std::lock_guard<std::mutex> lock(g_kernelMutex);
		if (section->DebugInfo == nullptr)
		{
			section->DebugInfo = new std::recursive_mutex;
		}
	}
	return static_cast<std::recursive_mutex*>(section->DebugInfo);
}

} // namespace

uint64_t ReplayWorkerDue()
{
	std::lock_guard<std::mutex> lock(g_kernelMutex);
	uint64_t due = UINT64_MAX;
	for (const auto& [id, worker] : g_replayWorkers.get())
		due = std::min(due, worker.due());
	return due;
}

void RunReplayWorker()
{
	std::unique_lock<std::mutex> lock(g_kernelMutex);
	auto& workers = g_replayWorkers.get();
	auto next = std::min_element(workers.begin(), workers.end(),
	                             [](const auto& a, const auto& b) { return a.second.due() < b.second.due(); });
	const DWORD id = next->first;
	next->second.running = true;
	g_kernelCondition.notify_all();
	g_kernelCondition.wait(lock, [&] {
		auto found = workers.find(id);
		return found == workers.end() || !found->second.running;
	});
}

void ReplayWorkerUntil(std::function<uint64_t()> due)
{
	std::unique_lock<std::mutex> lock(g_kernelMutex);
	YieldWorker(lock, std::move(due));
}

bool ReplaySleep(DWORD milliseconds)
{
	auto* replay = FrameReplay::Get();
	if (!replay)
		return false;
	if (t_currentThread)
	{
		ReplayWorkerUntil([due = SleepDeadline(milliseconds)] { return due; });
	}
	else
		replay->RunUntil(SleepDeadline(milliseconds));
	return true;
}

KernelObject::KernelObject(ObjectKind kind, bool signaledNow, bool autoResetObject)
	: signaled(signaledNow), autoReset(autoResetObject), kind_(kind)
{
}

ThreadObject::ThreadObject(DWORD threadId) : KernelObject(ObjectKind::Thread, false, false), id(threadId) {}

KernelObject* ObjectOfKind(HANDLE h, ObjectKind kind)
{
	if (h == nullptr || h == INVALID_HANDLE_VALUE)
	{
		SetLastError(ERROR_INVALID_HANDLE);
		return nullptr;
	}
	KernelObject* object = static_cast<KernelObject*>(h);
	if (object->Kind() != kind)
	{
		SetLastError(ERROR_INVALID_HANDLE);
		return nullptr;
	}
	return object;
}

HANDLE ToHandle(KernelObject* object)
{
	return static_cast<HANDLE>(object);
}

std::mutex& KernelMutex()
{
	return g_kernelMutex;
}

std::condition_variable& KernelCondition()
{
	return g_kernelCondition;
}

void SetObjectSignaled(KernelObject* object, bool signaled)
{
	{
		std::lock_guard<std::mutex> lock(g_kernelMutex);
		object->signaled = signaled;
	}
	g_kernelCondition.notify_all();
}

DWORD WaitForObjects(DWORD count, const HANDLE* handles, bool waitAll, DWORD milliseconds)
{
	if (count == 0 || count > MAXIMUM_WAIT_OBJECTS || handles == nullptr)
	{
		SetLastError(ERROR_INVALID_PARAMETER);
		return WAIT_FAILED;
	}
	std::vector<KernelObject*> objects(count);
	for (DWORD i = 0; i < count; i++)
	{
		if (handles[i] == nullptr || handles[i] == INVALID_HANDLE_VALUE)
		{
			SetLastError(ERROR_INVALID_HANDLE);
			return WAIT_FAILED;
		}
		objects[i] = static_cast<KernelObject*>(handles[i]);
	}

	std::unique_lock<std::mutex> lock(g_kernelMutex);
	auto satisfied = [&]() -> bool
	{
		if (waitAll)
		{
			for (KernelObject* object : objects)
			{
				if (!object->signaled)
				{
					return false;
				}
			}
			return true;
		}
		for (KernelObject* object : objects)
		{
			if (object->signaled)
			{
				return true;
			}
		}
		return false;
	};

	if (FrameReplay::Get() && milliseconds && !satisfied())
	{
		if (t_currentThread)
			YieldWorker(lock, [&, due = DeadlineIn(milliseconds)] { return satisfied() ? 0 : due; });
		else
		{
			lock.unlock();
			FrameReplay::Get()->RunUntil(DeadlineIn(milliseconds) - (milliseconds == INFINITE), [&] {
				std::lock_guard<std::mutex> guard(g_kernelMutex);
				return satisfied();
			});
			lock.lock();
		}
		if (milliseconds == INFINITE)
			g_kernelCondition.wait(lock, satisfied);
		else if (!satisfied())
			return WAIT_TIMEOUT;
	}
	else if (milliseconds == INFINITE)
	{
		g_kernelCondition.wait(lock, satisfied);
	}
	else if (!g_kernelCondition.wait_for(lock, std::chrono::milliseconds(milliseconds), satisfied))
	{
		return WAIT_TIMEOUT;
	}

	if (waitAll)
	{
		for (KernelObject* object : objects)
		{
			if (object->autoReset)
			{
				object->signaled = false;
			}
		}
		return WAIT_OBJECT_0;
	}
	for (DWORD i = 0; i < count; i++)
	{
		if (objects[i]->signaled)
		{
			if (objects[i]->autoReset)
			{
				objects[i]->signaled = false;
			}
			return WAIT_OBJECT_0 + i;
		}
	}
	return WAIT_FAILED; // unreachable: the predicate held under the lock
}

HANDLE StartThread(std::function<DWORD()> body, unsigned int stackSize)
{
	ThreadObject* object = new ThreadObject(g_nextThreadId.fetch_add(1));
	object->AddRef(); // one reference for the handle, one for the running thread

	ThreadStart* start = new ThreadStart{object, new std::function<DWORD()>(std::move(body))};
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	if (stackSize != 0)
	{
		pthread_attr_setstacksize(&attr, stackSize);
	}
	pthread_t thread;
	if (FrameReplay::Get())
	{
		std::lock_guard<std::mutex> lock(g_kernelMutex);
		g_replayWorkers.get().try_emplace(object->id);
	}
	int rc = pthread_create(&thread, &attr, ThreadMain, start);
	pthread_attr_destroy(&attr);
	if (rc != 0)
	{
		SetLastErrorFromErrno(rc);
		if (FrameReplay::Get())
		{
			std::lock_guard<std::mutex> lock(g_kernelMutex);
			g_replayWorkers.get().erase(object->id);
		}
		delete start->body;
		delete start;
		object->Release();
		object->Release();
		return nullptr;
	}
	pthread_detach(thread);
	return ToHandle(object);
}

DWORD CurrentThreadId()
{
	if (t_threadId == 0)
	{
		t_threadId = g_nextThreadId.fetch_add(1);
	}
	return t_threadId;
}

void FinishCurrentThread(DWORD exitCode)
{
	ThreadObject* object = t_currentThread;
	if (object == nullptr)
	{
		return;
	}
	t_currentThread = nullptr;
	{
		std::lock_guard<std::mutex> lock(g_kernelMutex);
		if (FrameReplay::Get())
			g_replayWorkers.get().erase(object->id);
		object->exitCode = exitCode;
		object->signaled = true;
	}
	g_kernelCondition.notify_all();
	object->Release();
}

void ExitCurrentThread(DWORD exitCode)
{
	FinishCurrentThread(exitCode);
	pthread_exit(nullptr);
}

} // namespace bw1

using namespace bw1;

/* ---------------------------------------------------------------------------------------------
 * Critical sections. The struct's DebugInfo holds a heap recursive mutex. RecursionCount counts how
 * often its owner has entered it; the other fields only make it look initialised to code that inspects it.
 * ------------------------------------------------------------------------------------------- */

extern "C" void WINAPI InitializeCriticalSection(LPCRITICAL_SECTION lpCriticalSection)
{
	lpCriticalSection->DebugInfo = new std::recursive_mutex;
	lpCriticalSection->LockCount = -1;
	lpCriticalSection->RecursionCount = 0;
	lpCriticalSection->OwningThread = nullptr;
	lpCriticalSection->LockSemaphore = nullptr;
	lpCriticalSection->SpinCount = 0;
}

extern "C" BOOL WINAPI InitializeCriticalSectionAndSpinCount(LPCRITICAL_SECTION lpCriticalSection, DWORD dwSpinCount)
{
	InitializeCriticalSection(lpCriticalSection);
	lpCriticalSection->SpinCount = dwSpinCount;
	return TRUE;
}

extern "C" DWORD WINAPI SetCriticalSectionSpinCount(LPCRITICAL_SECTION lpCriticalSection, DWORD dwSpinCount)
{
	DWORD previous = static_cast<DWORD>(lpCriticalSection->SpinCount);
	lpCriticalSection->SpinCount = dwSpinCount;
	return previous;
}

extern "C" void WINAPI EnterCriticalSection(LPCRITICAL_SECTION lpCriticalSection)
{
	std::recursive_mutex* mutex = MutexOf(lpCriticalSection);
	if (auto* replay = FrameReplay::Get(); replay && !mutex->try_lock())
	{
		// A replay runs one thread at a time, so the owner must get its turn.
		auto released = [&] { return lpCriticalSection->RecursionCount == 0; };
		if (t_currentThread)
		{
			std::unique_lock<std::mutex> lock(g_kernelMutex);
			++g_sectionWaiters;
			YieldWorker(lock, [&] { return released() ? 0 : UINT64_MAX; });
			--g_sectionWaiters;
		}
		else
			replay->RunUntil(UINT64_MAX - 1, released);
		mutex->lock();
	}
	else if (!replay)
		mutex->lock();
	++lpCriticalSection->RecursionCount;
}

extern "C" BOOL WINAPI TryEnterCriticalSection(LPCRITICAL_SECTION lpCriticalSection)
{
	if (!MutexOf(lpCriticalSection)->try_lock())
		return FALSE;
	++lpCriticalSection->RecursionCount;
	return TRUE;
}

extern "C" void WINAPI LeaveCriticalSection(LPCRITICAL_SECTION lpCriticalSection)
{
	--lpCriticalSection->RecursionCount;
	MutexOf(lpCriticalSection)->unlock();
	// The multimedia timers' thread has the highest priority, so it goes on at once.
	if (auto* replay = FrameReplay::Get(); replay && !t_currentThread && g_sectionWaiters)
		replay->RunUntil(replay->Nanoseconds());
}

extern "C" void WINAPI DeleteCriticalSection(LPCRITICAL_SECTION lpCriticalSection)
{
	delete static_cast<std::recursive_mutex*>(lpCriticalSection->DebugInfo);
	lpCriticalSection->DebugInfo = nullptr;
}

/* ---------------------------------------------------------------------------------------------
 * Events, handles and waits
 * ------------------------------------------------------------------------------------------- */

extern "C" HANDLE WINAPI CreateEventA(LPSECURITY_ATTRIBUTES lpEventAttributes, BOOL bManualReset, BOOL bInitialState,
                                      LPCSTR lpName)
{
	(void)lpEventAttributes;
	if (lpName != nullptr)
	{
		BW1_UNIMPLEMENTED("CreateEventA with a name: named events are not shared with other processes");
	}
	return ToHandle(new EventObject(bManualReset != FALSE, bInitialState != FALSE));
}

extern "C" BOOL WINAPI SetEvent(HANDLE hEvent)
{
	KernelObject* object = ObjectOfKind(hEvent, ObjectKind::Event);
	if (object == nullptr)
	{
		return FALSE;
	}
	SetObjectSignaled(object, true);
	// A thread waiting for the event runs at once, not when time next advances.
	if (auto* replay = FrameReplay::Get(); replay && !t_currentThread)
		replay->RunUntil(replay->Nanoseconds());
	return TRUE;
}

extern "C" BOOL WINAPI ResetEvent(HANDLE hEvent)
{
	KernelObject* object = ObjectOfKind(hEvent, ObjectKind::Event);
	if (object == nullptr)
	{
		return FALSE;
	}
	SetObjectSignaled(object, false);
	return TRUE;
}

extern "C" BOOL WINAPI CloseHandle(HANDLE hObject)
{
	if (hObject == nullptr || hObject == INVALID_HANDLE_VALUE)
	{
		SetLastError(ERROR_INVALID_HANDLE);
		return FALSE;
	}
	static_cast<KernelObject*>(hObject)->Release();
	return TRUE;
}

// APCs are never queued in this layer, so an alertable wait can never be interrupted by one and
// behaves exactly like a non-alertable wait.
extern "C" DWORD WINAPI WaitForSingleObject(HANDLE hHandle, DWORD dwMilliseconds)
{
	return WaitForObjects(1, &hHandle, false, dwMilliseconds);
}

extern "C" DWORD WINAPI WaitForSingleObjectEx(HANDLE hHandle, DWORD dwMilliseconds, BOOL bAlertable)
{
	(void)bAlertable;
	return WaitForObjects(1, &hHandle, false, dwMilliseconds);
}

extern "C" DWORD WINAPI WaitForMultipleObjects(DWORD nCount, const HANDLE* lpHandles, BOOL bWaitAll, DWORD dwMilliseconds)
{
	return WaitForObjects(nCount, lpHandles, bWaitAll != FALSE, dwMilliseconds);
}

extern "C" DWORD WINAPI WaitForMultipleObjectsEx(DWORD nCount, const HANDLE* lpHandles, BOOL bWaitAll,
                                                 DWORD dwMilliseconds, BOOL bAlertable)
{
	(void)bAlertable;
	return WaitForObjects(nCount, lpHandles, bWaitAll != FALSE, dwMilliseconds);
}

/* ---------------------------------------------------------------------------------------------
 * Threads
 * ------------------------------------------------------------------------------------------- */

extern "C" DWORD WINAPI GetCurrentThreadId(void)
{
	return CurrentThreadId();
}

// Priorities are not applied: the game runs fine at normal priority and nothing depends on them.
extern "C" BOOL WINAPI SetThreadPriority(HANDLE hThread, int nPriority)
{
	(void)nPriority;
	return ObjectOfKind(hThread, ObjectKind::Thread) != nullptr ? TRUE : FALSE;
}

/* ---------------------------------------------------------------------------------------------
 * Thread-local storage, backed by pthread keys
 * ------------------------------------------------------------------------------------------- */

extern "C" DWORD WINAPI TlsAlloc(void)
{
	pthread_key_t key;
	int rc = pthread_key_create(&key, nullptr);
	if (rc != 0)
	{
		SetLastErrorFromErrno(rc);
		return TLS_OUT_OF_INDEXES;
	}
	return static_cast<DWORD>(key);
}

extern "C" BOOL WINAPI TlsFree(DWORD dwTlsIndex)
{
	return pthread_key_delete(static_cast<pthread_key_t>(dwTlsIndex)) == 0 ? TRUE : FALSE;
}

extern "C" LPVOID WINAPI TlsGetValue(DWORD dwTlsIndex)
{
	SetLastError(0);
	return pthread_getspecific(static_cast<pthread_key_t>(dwTlsIndex));
}

extern "C" BOOL WINAPI TlsSetValue(DWORD dwTlsIndex, LPVOID lpTlsValue)
{
	int rc = pthread_setspecific(static_cast<pthread_key_t>(dwTlsIndex), lpTlsValue);
	if (rc != 0)
	{
		SetLastErrorFromErrno(rc);
		return FALSE;
	}
	return TRUE;
}
