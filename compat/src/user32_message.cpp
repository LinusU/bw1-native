// The Win32 message queue: posted messages, timers, the synthesised WM_PAINT, and the Peek/Get/Dispatch loop.
// SDL events are fed in by Pump() (user32_input.cpp).
#include "frame_replay.h"
#ifdef BW1_UNREAL_BRIDGE
#include "bridge.h"
#endif
#include "user32_internal.h"

#include <chrono>
#include <condition_variable>
#include <deque>

namespace bw1::user32
{
Window* FindPendingPaint(HWND filter, std::thread::id thread); // user32_window.cpp

namespace
{
struct Timer
{
	HWND hwnd;
	UINT_PTR id;
	UINT interval;
	uint64_t due;
	TIMERPROC proc;
};

struct Queue
{
	std::mutex lock;
	std::condition_variable wake;
	std::deque<MSG> messages;
	std::vector<Timer> timers;
	bool quitPosted = false;
	int quitCode = 0;
	std::map<std::string, UINT> registeredMessages;
	UINT_PTR nextTimerId = 0x1000;
};

// Immortal: other threads post messages while exit() runs static destructors.
Queue& Q()
{
	static Immortal<Queue> queue;
	return queue.get();
}

thread_local DWORD t_messageTime = 0;

uint64_t NowMs()
{
	return GetTickCount64();
}

MSG Make(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	MSG msg = {};
	msg.hwnd = hwnd;
	msg.message = message;
	msg.wParam = wParam;
	msg.lParam = lParam;
	// Mouse callbacks compare message times against the game clock and with each other.
	auto* replay = FrameReplay::Get();
	msg.time = replay ? replay->MessageMs() : (DWORD)GetTickCount();
	msg.pt.x = Input().mouseX;
	msg.pt.y = Input().mouseY;
	return msg;
}

bool InRange(UINT message, UINT min, UINT max) { return (min == 0 && max == 0) || (message >= min && message <= max); }

// A thread-less hwnd filter matches the windows the calling thread owns, as in Windows.
bool Matches(HWND filter, HWND hwnd)
{
	if (filter)
		return filter == hwnd;
	if (!hwnd)
		return true;
	Window* window = Find(hwnd);
	return window && window->owner == std::this_thread::get_id();
}

void Enqueue(const MSG& msg)
{
	Queue& q = Q();
	std::lock_guard<std::mutex> guard(q.lock);
	// Like Windows, collapse a run of mouse moves into the latest one.
	if (msg.message == WM_MOUSEMOVE && !q.messages.empty() && q.messages.back().message == WM_MOUSEMOVE &&
	    q.messages.back().hwnd == msg.hwnd)
		q.messages.back() = msg;
	else
		q.messages.push_back(msg);
	q.wake.notify_all();
}
} // namespace

void Post(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	MSG msg = Make(hwnd, message, wParam, lParam);
	if (auto* replay = FrameReplay::Get())
		msg.time = replay->InputMs();
	Enqueue(msg);
}

void PurgeMessages(HWND hwnd)
{
	Queue& q = Q();
	std::lock_guard<std::mutex> guard(q.lock);
	std::erase_if(q.messages, [&](const MSG& msg) { return msg.hwnd == hwnd; });
	std::erase_if(q.timers, [&](const Timer& timer) { return timer.hwnd == hwnd; });
}

// Returns true when a message matching the filter was found (and removed when `remove`).
static bool Retrieve(MSG* out, HWND hwnd, UINT min, UINT max, bool remove)
{
	Queue& q = Q();
	if (IsUIThread())
		Pump(0);
	std::lock_guard<std::mutex> guard(q.lock);
	for (auto it = q.messages.begin(); it != q.messages.end(); ++it)
	{
		if (!Matches(hwnd, it->hwnd) || !InRange(it->message, min, max))
			continue;
		*out = *it;
		if (remove)
			q.messages.erase(it);
		return true;
	}
	// WM_QUIT belongs to the thread, not to a window: a window filter never returns it.
	if (q.quitPosted && !hwnd && InRange(WM_QUIT, min, max))
	{
		*out = Make(nullptr, WM_QUIT, (WPARAM)q.quitCode, 0);
		if (remove)
			q.quitPosted = false;
		return true;
	}
	if (InRange(WM_TIMER, min, max))
	{
		uint64_t now = NowMs();
		for (Timer& timer : q.timers)
		{
			if (timer.due > now || !Matches(hwnd, timer.hwnd))
				continue;
			*out = Make(timer.hwnd, WM_TIMER, timer.id, (LPARAM)timer.proc);
			if (remove)
				timer.due = now + timer.interval;
			return true;
		}
	}
	if (InRange(WM_PAINT, min, max))
	{
		if (Window* window = FindPendingPaint(hwnd, std::this_thread::get_id()))
		{
			*out = Make(ToHandle(window), WM_PAINT, 0, 0);
			// A procedure that ignores WM_PAINT would otherwise be handed it forever.
			if (remove)
				window->needsPaint = false;
			return true;
		}
	}
	return false;
}

// Milliseconds until the next timer is due, capped, for the blocking wait in GetMessage.
static int NextWakeMs()
{
	Queue& q = Q();
	std::lock_guard<std::mutex> guard(q.lock);
	uint64_t now = NowMs();
	uint64_t next = now + 50;
	for (const Timer& timer : q.timers)
		next = std::min(next, timer.due);
	return next > now ? (int)(next - now) : 0;
}
} // namespace bw1::user32

using namespace bw1::user32;

extern "C"
{
BOOL WINAPI PeekMessageA(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax, UINT wRemoveMsg)
{
	MSG msg;
	if (!Retrieve(&msg, hWnd, wMsgFilterMin, wMsgFilterMax, (wRemoveMsg & PM_REMOVE) != 0))
		return FALSE;
	t_messageTime = msg.time;
	*lpMsg = msg;
	return TRUE;
}

BOOL WINAPI GetMessageA(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax)
{
	for (;;)
	{
		MSG msg;
		if (Retrieve(&msg, hWnd, wMsgFilterMin, wMsgFilterMax, true))
		{
			t_messageTime = msg.time;
			*lpMsg = msg;
			return msg.message != WM_QUIT;
		}
		if (IsUIThread())
			Pump(NextWakeMs());
		else
		{
			Queue& q = Q();
			std::unique_lock<std::mutex> guard(q.lock);
			q.wake.wait_for(guard, std::chrono::milliseconds(NextWakeMs() + 1));
		}
	}
}

BOOL WINAPI WaitMessage(void)
{
	MSG msg;
	while (!Retrieve(&msg, nullptr, 0, 0, false))
	{
		if (IsUIThread())
			Pump(NextWakeMs());
		else
		{
			Queue& q = Q();
			std::unique_lock<std::mutex> guard(q.lock);
			q.wake.wait_for(guard, std::chrono::milliseconds(NextWakeMs() + 1));
		}
	}
	return TRUE;
}

// WM_CHAR comes straight from SDL's text input events (right after the key press they belong to), so
// there is nothing left for TranslateMessage to translate.
BOOL WINAPI TranslateMessage(const MSG* lpMsg)
{
	(void)lpMsg;
	return FALSE;
}

LRESULT WINAPI DispatchMessageA(const MSG* lpMsg)
{
	if (lpMsg->message == WM_TIMER && lpMsg->lParam)
	{
		reinterpret_cast<TIMERPROC>(lpMsg->lParam)(lpMsg->hwnd, WM_TIMER, lpMsg->wParam, lpMsg->time);
		return 0;
	}
	return SendTo(lpMsg->hwnd, lpMsg->message, lpMsg->wParam, lpMsg->lParam);
}

BOOL WINAPI PostMessageA(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
	if (hWnd == HWND_BROADCAST)
		BW1_UNIMPLEMENTED("PostMessageA(HWND_BROADCAST)");
	if (hWnd && !Find(hWnd))
		return FALSE;
#ifdef BW1_UNREAL_BRIDGE
	// The game's mouse thread looks where the cursor is every 40 ms, for movements that Windows sent no
	// message for. With the bridge there are none, and its message could undo a later movement.
	if (Msg == WM_APP + 9 && bw1::bridge::Launched() && !IsUIThread())
		return TRUE;
#endif
	Enqueue(Make(hWnd, Msg, wParam, lParam));
	return TRUE;
}

LRESULT WINAPI SendMessageA(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
	if (hWnd == HWND_BROADCAST)
		BW1_UNIMPLEMENTED("SendMessageA(HWND_BROADCAST)");
	return SendTo(hWnd, Msg, wParam, lParam);
}

void WINAPI PostQuitMessage(int nExitCode)
{
	Queue& q = Q();
	std::lock_guard<std::mutex> guard(q.lock);
	q.quitPosted = true;
	q.quitCode = nExitCode;
	q.wake.notify_all();
}

UINT WINAPI RegisterWindowMessageA(LPCSTR lpString)
{
	Queue& q = Q();
	std::lock_guard<std::mutex> guard(q.lock);
	auto it = q.registeredMessages.find(lpString);
	if (it == q.registeredMessages.end())
		it = q.registeredMessages.emplace(lpString, 0xC000 + (UINT)q.registeredMessages.size()).first;
	return it->second;
}

LONG WINAPI GetMessageTime(void) { return (LONG)t_messageTime; }

UINT_PTR WINAPI SetTimer(HWND hWnd, UINT_PTR nIDEvent, UINT uElapse, TIMERPROC lpTimerFunc)
{
	Queue& q = Q();
	std::lock_guard<std::mutex> guard(q.lock);
	UINT interval = std::max<UINT>(uElapse, USER_TIMER_MINIMUM);
	if (!hWnd)
		nIDEvent = q.nextTimerId++;
	for (Timer& timer : q.timers)
	{
		if (timer.hwnd == hWnd && timer.id == nIDEvent)
		{
			timer.interval = interval;
			timer.due = NowMs() + interval;
			timer.proc = lpTimerFunc;
			return nIDEvent;
		}
	}
	q.timers.push_back({hWnd, nIDEvent, interval, NowMs() + interval, lpTimerFunc});
	return nIDEvent;
}

BOOL WINAPI KillTimer(HWND hWnd, UINT_PTR uIDEvent)
{
	Queue& q = Q();
	std::lock_guard<std::mutex> guard(q.lock);
	size_t timers = q.timers.size();
	std::erase_if(q.timers, [&](const Timer& timer) { return timer.hwnd == hWnd && timer.id == uIDEvent; });
	std::erase_if(q.messages, [&](const MSG& msg) { return msg.message == WM_TIMER && msg.hwnd == hWnd && msg.wParam == uIDEvent; });
	return q.timers.size() != timers;
}

// The game has no accelerator table (LoadAcceleratorsA returns a placeholder), so nothing is ever translated.
int WINAPI TranslateAcceleratorA(HWND hWnd, HACCEL hAccTable, LPMSG lpMsg)
{
	(void)hWnd;
	(void)hAccTable;
	(void)lpMsg;
	return 0;
}
} // extern "C"
