// Optional headless replay. The render thread publishes a presentation count and
// the UI thread consumes the corresponding batches only once, even on repeated pumps.
#pragma once

#include <atomic>
#include <cstdint>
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

	uint64_t Nanoseconds() const
	{
		const auto n = Frame();
		return times.empty() ? uint64_t(n) * 1000000000 / hz : times[n];
	}
	uint64_t TickMs() const
	{
		// Drydock starts at ten minutes of uptime with a 10 ms timer period.
		// Preserve the original fixed-rate clock for standalone recordings.
		const auto ns = Nanoseconds();
		// Drydock schedules refreshes in whole nanoseconds. A nominal
		// 100 ms boundary can arrive at 99,999,999 ns. Round to the
		// nearest millisecond before applying the guest tick period.
		return times.empty() ? ns / 1000000 : 600000 + (ns + 500000) / 10000000 * 10;
	}
	unsigned limit, hz;
	bool doubleClicks;
	std::vector<Event> events;

private:
	explicit FrameReplay(const char* path);
	void AdvanceAudio();
	void DispatchTimers();
	void DispatchWorkers();
	std::atomic<unsigned> frame{0};
	std::vector<unsigned> captures;
	std::vector<uint64_t> times;
	std::string directory;
};
} // namespace bw1
