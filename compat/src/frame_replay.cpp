#include "frame_replay.h"
#include "kernel_object.h"
#include "headless.h"

#include <dlfcn.h>
#include <pthread.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

// src/replay_state.cpp and compat/src/crt.cpp
extern "C" void bw1_replay_state(uint32_t (&state)[3]);
extern "C" uint32_t bw1_rand_state(void);

namespace bw1
{
// Return addresses of clock reads in the original: LH3DTexture::Activate and the mixer's thread.
static constexpr uint32_t kReadByTexture = 0x00838308;
static constexpr uint32_t kReadByMixer = 0x1802d5b8;
// CPUCheck::GetCPUSpeed's, which the native game doesn't make: it does not measure the speed.
static constexpr std::array<uint32_t, 2> kReadsForSpeed = {0x004729b8, 0x004729c4};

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
	// Drydock's --log-clock-reads: time in nanoseconds (64 bits), frame, milliseconds, caller, thread and
	// kind. The game's DLLs, which are loaded above the program, read the clock too. Their replacements
	// here don't, but can ask when the originals did.
	if (const char* clock = getenv("BW1_CLOCK_READS"); clock && *clock)
	{
		std::ifstream log(clock, std::ios::binary);
		if (!log)
			invalid();
		std::array<uint32_t, 7> read;
		uint32_t mixer = 0;
		while (log.read(reinterpret_cast<char*>(read.data()), sizeof(read)))
		{
			const uint64_t ns = read[0] | uint64_t(read[1]) << 32;
			enum Kind
			{
				kTicks,
				kLocalTimeRead,
				kTimerStarted,
				kCalled,
			};
			if (read[6] == kLocalTimeRead)
				read[4] = kLocalTime;
			else if (read[6] == kTimerStarted)
				read[4] = kTimerStart;
			if (read[6] != kTicks || read[4] >= 0x10000000)
			{
				if (read[4] == kReadByMixer)
					mixer = read[5];
				const Thread thread = read[5] <= kTimers ? Thread(read[5]) : read[5] == mixer ? kMixer : kWorker;
				moments[{read[4], thread}].push_back(ns);
				continue;
			}
			if (std::find(kReadsForSpeed.begin(), kReadsForSpeed.end(), read[4]) != kReadsForSpeed.end())
				continue;
			if (read[2] >= reads.size())
				reads.resize(read[2] + 1);
			reads[read[2]].push_back({ns, read[3], read[4] == kReadByTexture});
		}
	}
	if (const char* log = getenv("BW1_LOG_CLOCK_READS"); log && *log && !(readLog = fopen(log, "wb")))
		invalid();
	if (const char* log = getenv("BW1_STATE_LOG"); log && *log && !(stateLog = fopen(log, "w")))
		invalid();
	// The singleton outlives the game's shutdown handlers.
	std::atexit([] { fprintf(stderr, "bw1-frame: exited at %u\n", FrameReplay::Get()->Frame()); });
}

// Whether a clock read comes from LH3DTexture::Activate.
static bool ReadsForTexture(const void* caller)
{
	static std::map<const void*, bool> callers;
	auto [found, added] = callers.try_emplace(caller);
	Dl_info info;
	if (added && dladdr(caller, &info) && info.dli_sname)
		found->second = strcmp(info.dli_sname, "_ZN11LH3DTexture8ActivateEi") == 0;
	return found->second;
}

uint64_t FrameReplay::ReadTickMs(const void* caller)
{
	if (!pthread_main_np())
		return TickMs();
	const unsigned now = Frame();
	if (readFrame != now)
	{
		readFrame = now;
		readIndex = 0;
	}
	uint64_t ms = TickMs();
	if (now < reads.size() && !reads[now].empty())
	{
		// The game reads the clock each time it changes the texture. How often it does depends on the order
		// in which it draws, so those reads are only matched between the others. Reads beyond the recorded
		// ones repeat the last.
		const std::vector<Read>& recorded = reads[now];
		const bool texture = ReadsForTexture(caller);
		while (!texture && readIndex < recorded.size() && recorded[readIndex].texture)
			++readIndex;
		if (readIndex < recorded.size() && recorded[readIndex].texture == texture)
			++readIndex;
		if (readIndex > 0)
		{
			RunUntil(recorded[readIndex - 1].ns);
			ms = recorded[readIndex - 1].ms;
		}
	}
	if (readLog)
	{
		static const Dl_info image = [] {
			Dl_info info{};
			dladdr(reinterpret_cast<const void*>(&FrameReplay::Get), &info);
			return info;
		}();
		const uint64_t ns = Nanoseconds();
		const uint32_t record[] = {uint32_t(ns), uint32_t(ns >> 32), now, uint32_t(ms),
		                           uint32_t(uintptr_t(caller) - uintptr_t(image.dli_fbase)), 0, 0};
		fwrite(record, sizeof(record), 1, readLog);
	}
	return ms;
}

uint64_t FrameReplay::NextMoment(uint32_t moment, Thread thread, uint64_t after) const
{
	auto found = moments.find({moment, thread});
	if (found == moments.end())
		return 0;
	auto next = std::upper_bound(found->second.begin(), found->second.end(), after);
	return next == found->second.end() ? 0 : *next;
}

void FrameReplay::AwaitMoment(uint32_t moment, Thread other)
{
	if (!pthread_main_np())
	{
		const uint64_t busy = 50000000;
		if (const uint64_t next = NextMoment(moment, other); next != 0 && next - Nanoseconds() < busy)
			ReplayWorkerUntil([next] { return next; });
		return;
	}
	const uint64_t next = NextMoment(moment, kFirst);
	const unsigned now = Frame();
	if (next == 0 || (now + 1 < times.size() && next > times[now + 1]))
		return;
	if (now < reads.size())
	{
		auto read = reads[now].begin() + (readFrame == now ? readIndex : 0);
		read = std::find_if(read, reads[now].end(), [](const Read& r) { return !r.texture; });
		if (read != reads[now].end() && next > read->ns)
			return;
	}
	RunUntil(next);
}

void FrameReplay::RunUntil(uint64_t ns)
{
	RunUntil(ns, [] { return false; });
}

void FrameReplay::RunUntil(uint64_t ns, const std::function<bool()>& done)
{
	while (!done())
	{
		const uint64_t due = ReplayWorkerDue();
		if (due > ns)
		{
			clock = std::max(clock.load(), ns);
			break;
		}
		clock = std::max(clock.load(), due);
		RunReplayWorker();
	}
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
	if (stateLog)
	{
		uint32_t state[3]{};
		bw1_replay_state(state);
		fprintf(stateLog, "%u %u %u %u %u\n", now, state[0], state[1], state[2], bw1_rand_state());
	}
	// Speech completion and video callbacks affect script branching. Advance
	// those clocks on the presenting thread before servicing the next frame.
	RunUntil(times.empty() ? uint64_t(now) * 1000000000 / hz : times[now]);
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

// The compiler step in tools/x87_single.py calls this in the functions where it matters how far the other
// threads of the original had come.
extern "C" void bw1_replay_call(uint32_t address)
{
	if (auto* replay = bw1::FrameReplay::Get())
		replay->AwaitMoment(address);
}
