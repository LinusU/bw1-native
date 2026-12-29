// Optional headless replay. The render thread publishes a presentation count and
// the UI thread consumes the corresponding batches only once, even on repeated pumps.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace bw1
{
class FrameReplay
{
public:
	struct Event
	{
		unsigned after;
		std::string kind;
		int a, b, c, d;
	};

	static FrameReplay* Get();
	std::string CapturePath() const;
	void Presented();
	unsigned Frame() const { return frame.load(); }

	bool WithinDoubleClickTime(unsigned first, unsigned second) const
	{
		// Drydock stamps input messages in whole milliseconds, even on a
		// long loading frame. Its 10 ms GetTickCount period doesn't apply here.
		if (!times.empty())
			return times[second] / 1000000 - times[first] / 1000000 <= 500;
		return second - first <= hz / 2;
	}

	// The replay's clock. It advances with the game's own clock reads and with each presentation.
	uint64_t Nanoseconds() const { return clock.load(); }
	// Advances the clock, running the other threads that are due until then in the order of their
	// deadlines. Only for the game's first thread.
	void RunUntil(uint64_t ns);
	// The same, but stops once the condition holds.
	void RunUntil(uint64_t ns, const std::function<bool()>& done);
	uint64_t TickMs() const
	{
		// Drydock starts at ten minutes of uptime with a 10 ms timer period.
		// Preserve the original fixed-rate clock for standalone recordings.
		const auto ns = Nanoseconds();
		// Drydock schedules refreshes in whole nanoseconds. A nominal
		// 100 ms boundary can arrive at 99,999,999 ns. Round to the
		// nearest millisecond before applying the guest tick period.
		// With recorded clock reads the clock is past the boundary.
		return times.empty() ? ns / 1000000 : 600000 + (ns + (reads.empty() ? 500000 : 0)) / 10000000 * 10;
	}
	// Drydock stamps messages in whole milliseconds, not in timer periods.
	uint32_t MessageMs() const { return times.empty() ? TickMs() : 600000 + Nanoseconds() / 1000000; }
	// Input arrives with the presentation, before the game reads the clock again.
	uint32_t InputMs() const { return times.empty() ? TickMs() : 600000 + times[Frame()] / 1000000; }
	// GetTickCount. The first thread gets the clock reads of BW1_CLOCK_READS, if set.
	uint64_t ReadTickMs(const void* caller);
	// Something the original did that its log of clock reads shows: a clock read of one of its DLLs, by its
	// return address, an address logged with --log-calls, or one of these.
	enum Moment : uint32_t
	{
		kTimerStart, // timeSetEvent
		kLocalTime,  // GetLocalTime, also in time()
		// The game's mouse thread starts to look where the cursor is.
		kCursorPoll = 0x007dbd80,
	};
	// The threads of the original: the game's first, the one that runs multimedia timers, that of the
	// mixer, and those of the game.
	enum Thread
	{
		kFirst,
		kTimers,
		kMixer,
		kWorker,
	};
	// When the original next did this on such a thread, or 0 if that isn't recorded.
	uint64_t NextMoment(uint32_t moment, Thread thread) const { return NextMoment(moment, thread, Nanoseconds()); }
	// When it first did after another time.
	uint64_t NextMoment(uint32_t moment, Thread thread, uint64_t after) const;
	// Called where the original did this, which shows how long the calling thread had been busy. The first
	// thread advances the clock to the recorded time, unless the game itself read the clock or presented
	// before that. Another one, of which the kind has to be given if it is not the game's own, waits for it
	// unless it is too far off to be the same.
	void AwaitMoment(uint32_t moment, Thread other = kWorker);
	unsigned limit, hz;
	bool doubleClicks;
	std::vector<Event> events;

private:
	explicit FrameReplay(const char* path);
	std::atomic<uint64_t> clock{0};
	std::atomic<unsigned> frame{0};
	std::vector<unsigned> captures;
	std::vector<uint64_t> times;
	// The recorded clock reads of each frame, and the next one to give out.
	struct Read
	{
		uint64_t ns;
		uint32_t ms;
		bool texture;
	};
	std::vector<std::vector<Read>> reads;
	std::map<std::pair<uint32_t, Thread>, std::vector<uint64_t>> moments;
	unsigned readFrame = 0;
	size_t readIndex = 0;
	// BW1_LOG_CLOCK_READS: the same records for this run, callers as offsets into the executable.
	FILE* readLog = nullptr;
	// BW1_STATE_LOG: after each presentation its number, the game's two random seeds, its turn and the seed of rand().
	FILE* stateLog = nullptr;
	std::string directory;
};
} // namespace bw1
