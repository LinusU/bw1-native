#include "frame_replay.h"
#include "headless.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace bw1
{
FrameReplay* FrameReplay::Get()
{
	static FrameReplay* replay = []() -> FrameReplay* {
		const char* path = getenv("BW1_FRAME_REPLAY");
		return path && *path ? new FrameReplay(path) : nullptr;
	}();
	return replay;
}

FrameReplay::FrameReplay(const char* path)
{
	std::ifstream file(path);
	std::string magic;
	auto invalid = [path] {
		fprintf(stderr, "Invalid headless frame replay %s\n", path);
		std::abort();
	};
	if (!Headless() || !(file >> magic >> limit >> hz >> doubleClicks) ||
	    (magic != "BW1FRAMES1" && magic != "BW1FRAMES2") || !limit || !hz)
		invalid();
	directory = std::filesystem::path(path).parent_path().string();
	if (magic == "BW1FRAMES2")
	{
		// First entry is the origin. Each following time takes effect only
		// once that presentation has completed, just like its input batch.
		times.push_back(0);
		for (unsigned i = 0; i < limit; ++i)
		{
			uint64_t ns;
			if (!(file >> ns) || ns < times.back() || ns - times.back() > 30000000000ULL)
				invalid();
			times.push_back(ns);
		}
	}
	Event event;
	while (file >> std::ws && !file.eof())
	{
		if (!(file >> event.after >> event.kind >> event.a >> event.b >> event.c >> event.d) || event.after > limit)
			invalid();
		if (event.kind == "capture")
			captures.push_back(event.after);
		else
			events.push_back(event);
	}
	if (!std::is_sorted(captures.begin(), captures.end()) || captures.empty() || captures.front() == 0 ||
	    !std::is_sorted(events.begin(), events.end(), [](const Event& x, const Event& y) { return x.after < y.after; }))
		invalid();
	// The singleton outlives the game's shutdown handlers.
	std::atexit([] { fprintf(stderr, "bw1-frame: exited at %u\n", FrameReplay::Get()->Frame()); });
}

std::string FrameReplay::CapturePath() const
{
	unsigned next = Frame() + 1;
	if (!std::binary_search(captures.begin(), captures.end(), next))
		return {};
	char filename[32];
	snprintf(filename, sizeof(filename), "%08u.png", next);
	return (std::filesystem::path(directory) / filename).string();
}

void FrameReplay::Presented()
{
	unsigned now = ++frame;
	// Speech completion and video callbacks affect script branching. Advance
	// those clocks on the presenting thread before servicing the next frame.
	AdvanceAudio();
	DispatchTimers();
	DispatchWorkers();
	if (now % 300 == 0 || now == limit)
		fprintf(stderr, "bw1-frame: presented %u of %u\n", now, limit);
	// Like Drydock's bounded run, end immediately after the final readback.
	// Do not inject a quit event or trigger a new autosave in the test profile.
	if (now == limit)
	{
		fprintf(stderr, "bw1-frame: frame limit reached\n");
		fflush(nullptr);
		std::_Exit(0);
	}
}
} // namespace bw1
