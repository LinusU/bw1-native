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

	uint64_t Nanoseconds() const { return (uint64_t)Frame() * 1000000000 / hz; }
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
	std::string directory;
};
} // namespace bw1
