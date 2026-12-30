// One game presentation per step on a private inherited Unix stream. The
// guest can never get ahead of Unreal, even when it is held for a comparison.

// The game's x86 layout checks are disabled in compat/include/assert.h.
// The wire's belong to the transport and must be checked on the host.
#include <assert.h>
#undef static_assert
#include "bridge.h"
#include "extra.h"
#include "check.h"
#include "frame_replay.h"
#include "gpu.h"
#include "headless.h"
#include "user32_internal.h"

#include <pthread.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <unistd.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

namespace bw1::bridge
{
namespace
{
constexpr int64_t kMillisecond = 1000000;

int64_t RealNow()
{
	return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
	    .count();
}

// The game's clock. A step moves it, and then it stands still, so that everything in a frame is
// computed for the same moment. A frame that takes longer than the grace (a loading screen, or a
// loop that waits for something without presenting) goes on in real time from there.
//
// The game's other threads wait in real time and must not see time stop: their clock runs on
// between the steps, a little ahead of the first thread's, and never back.
struct Clock
{
	static constexpr int64_t kGrace = 50 * kMillisecond;
	// How far the other threads can get ahead while the game waits for a step.
	static constexpr int64_t kAhead = 100 * kMillisecond;

	std::mutex mutex;
	// The clock starts after ten minutes of uptime: the game takes a tick count of zero as "not set".
	int64_t base = 600000 * kMillisecond;
	int64_t since = RealNow();
	int64_t grace = kGrace;
	bool    waiting = false;
	int64_t others = 0;

	// Only for the first thread, which is also the only one that moves the clock. It stands still
	// from when a frame is finished.
	int64_t First() const
	{
		return waiting ? base : base + std::max<int64_t>(0, RealNow() - since - grace);
	}

	int64_t Other()
	{
		std::lock_guard<std::mutex> lock(mutex);
		auto                        real = RealNow() - since;
		others = std::max(others, base + (waiting ? std::min(real, kAhead) : real));
		return others;
	}

	void Wait()
	{
		auto                        now = First();
		std::lock_guard<std::mutex> lock(mutex);
		base = now;
		since = RealNow();
		waiting = true;
	}

	void Step(double dt)
	{
		std::lock_guard<std::mutex> lock(mutex);
		base += std::llround(dt * 1e9);
		since = RealNow();
		waiting = false;
	}

	// There are no more steps, so the game goes on by itself.
	void Release()
	{
		auto                        now = First();
		std::lock_guard<std::mutex> lock(mutex);
		base = now;
		since = RealNow();
		waiting = false;
		grace = 0;
	}
};

struct Connection
{
	std::atomic<int>         fd{-1};
	bool                     launched = false;
	Clock                    clock;
	int64_t                  date = 0; // Unix time in microseconds of clock 0, or 0 for the real one.
	std::mutex               cursorMutex;
	uint64_t                 frame = 0;
	uint64_t                 sets = 0;
	wire::Step               step{};
	std::vector<wire::Event> events;
	std::vector<uint8_t>     pixels;
	Packet                   packet;
	bool                     enteredGame = false;

	Connection()
	{
		auto* socket = getenv("BW1_BRIDGE_FD");
		if (!socket)
			return;
		char* end;
		long  n = strtol(socket, &end, 10);
		int   yes = 1;
		if (!Headless() || FrameReplay::Get() || n < 0 || n > INT_MAX || !*socket || *end ||
		    setsockopt(n, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof(yes)) != 0)
		{
			fprintf(stderr, "bw1: invalid native bridge launch\n");
			std::abort();
		}
		// A frame should fit, so that the two ends don't take turns to copy it in small pieces.
		int size = 4 << 20;
		setsockopt(n, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
		setsockopt(n, SOL_SOCKET, SO_RCVBUF, &size, sizeof(size));
		if (auto* text = getenv("BW1_BRIDGE_DATE"))
			date = strtoll(text, nullptr, 10) * 1000000 - clock.base / 1000;
		// To run the same twice, however long the loading takes.
		if (auto* text = getenv("BW1_BRIDGE_GRACE"))
			clock.grace = std::llround(strtod(text, nullptr) * 1e9);
		launched = true;
		fd = (int)n;
	}

	// The other end is gone or wants the game to close. It saves and exits by itself, but not
	// from everywhere.
	void Stop()
	{
		if (fd < 0)
			return;
		close(fd);
		fd = -1;
		step = {};
		events.clear();
		clock.Release();
		// The first-run profile dialog loops until a player responds and
		// ignores SC_CLOSE. No game is running to autosave at this point.
		if (!enteredGame)
		{
			std::fflush(nullptr);
			std::_Exit(0);
		}
		// Should the game hang while it closes.
		std::thread([] {
			std::this_thread::sleep_for(std::chrono::seconds(20));
			std::fflush(nullptr);
			std::_Exit(0);
		}).detach();
		if (auto* window = user32::MainWindow())
			user32::Post(user32::ToHandle(window), WM_SYSCOMMAND, SC_CLOSE, 0);
	}

	bool Receive(void* bytes, size_t count)
	{
		auto* p = static_cast<uint8_t*>(bytes);
		while (count)
		{
			ssize_t n = ::recv(fd, p, count, 0);
			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0)
				return false;
			p += n;
			count -= n;
		}
		return true;
	}

	bool Send(iovec* parts, int count)
	{
		while (count)
		{
			if (!parts->iov_len)
			{
				++parts;
				--count;
				continue;
			}
			msghdr message{};
			message.msg_iov = parts;
			message.msg_iovlen = count;
			ssize_t n = ::sendmsg(fd, &message, 0);
			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0)
				return false;
			for (size_t left = n; left;)
			{
				auto part = std::min(left, parts->iov_len);
				parts->iov_base = static_cast<uint8_t*>(parts->iov_base) + part;
				parts->iov_len -= part;
				left -= part;
				if (!parts->iov_len)
				{
					++parts;
					--count;
				}
			}
		}
		return true;
	}

	void Next()
	{
		if (!clock.waiting)
			clock.Wait();
		if (!Receive(&step, sizeof(step)) || step.magic != wire::kStepMagic || !(step.dt >= 0) ||
		    step.event_count > 65536 - events.size() || (step.flags & wire::kStepQuit))
			return Stop();
		// A loading screen can present more than once between message pumps.
		// Keep the earlier edges until the UI thread consumes them.
		if (step.event_count)
		{
			auto pending = events.size();
			events.resize(pending + step.event_count);
			if (!Receive(events.data() + pending, step.event_count * sizeof(wire::Event)))
				return Stop();
		}
		clock.Step(std::min(step.dt, 10.0));
	}

	void Picture(SDL_GPUTexture* texture, int w, int h, int x, int y, int width, int height)
	{
		if (x < 0 || y < 0 || width <= 0 || height <= 0 || x + width > w || y + height > h)
			return;
		auto* copy = gpu::DownloadBegin(texture, w, h);
		if (!copy)
			return;
		struct Crop
		{
			int                   w, x, y, width, height;
			std::vector<uint8_t>& pixels;
		} crop{w, x, y, width, height, pixels};
		auto grab = [](const void* src, size_t, void* user) {
			auto& c = *static_cast<Crop*>(user);
			c.pixels.resize((size_t)c.width * c.height * 4);
			for (int row = 0; row < c.height; ++row)
			{
				auto* from = (const uint8_t*)src + ((size_t)(row + c.y) * c.w + c.x) * 4;
				auto* to = c.pixels.data() + (size_t)row * c.width * 4;
				memcpy(to, from, c.width * 4);
				for (int i = 3; i < c.width * 4; i += 4)
					to[i] = 255;
			}
		};
		if (gpu::DownloadFinish(copy, true, grab, &crop) == 1)
			packet.header.flags |= wire::kPresentPicture;
		else
			pixels.clear();
	}
};

Connection& State()
{
	static Connection* state = new Connection;
	return *state;
}

template <typename T> iovec Part(std::vector<T>& data)
{
	return {data.data(), data.size() * sizeof(T)};
}
} // namespace

bool Active()
{
	return State().fd >= 0;
}

bool Launched()
{
	return State().launched;
}

uint64_t Now()
{
	auto& clock = State().clock;
	return pthread_main_np() ? clock.First() : clock.Other();
}

int64_t WallTime()
{
	if (State().date)
		return State().date + Now() / 1000;
	timeval now{};
	gettimeofday(&now, nullptr);
	return int64_t(now.tv_sec) * 1000000 + now.tv_usec;
}

void Screen(unsigned long& width, unsigned long& height)
{
	auto* text = Launched() ? getenv("BW1_BRIDGE_SCREEN") : nullptr;
	if (!text)
		return;
	char rest;
	if (sscanf(text, "%lux%lu%c", &width, &height, &rest) != 2 || width < 640 || height < 480 || width > 8192 ||
	    height > 8192)
	{
		fprintf(stderr, "bw1: BW1_BRIDGE_SCREEN has to be <width>x<height>, from 640x480\n");
		std::abort();
	}
}

void PumpInput(void (*send)(const wire::Event&, void*), void* window)
{
	auto& s = State();
	if (!s.step.magic)
		s.Next();
	for (const auto& event : s.events)
		send(event, window);
	s.events.clear();
}

void CursorSet()
{
	auto&                       s = State();
	std::lock_guard<std::mutex> lock(s.cursorMutex);
	s.sets++;
}

bool Watched()
{
	// To compare with what the game draws when it draws all the time.
	static const bool always = getenv("BW1_BRIDGE_DRAW") != nullptr;
	auto&             s = State();
	// What is not of the land may not fill the picture, so there the next one shows the ones before it.
	return always || !s.step.magic || (s.step.flags & wire::kStepPicture) ||
	       (s.packet.header.flags & wire::kPresentPictureOnly);
}

void Present(SDL_GPUTexture* texture, int w, int h, int x, int y, int width, int height)
{
	auto& s = State();
	if (!s.step.magic && s.fd >= 0)
		s.Next();
	if (s.fd < 0)
	{
		auto* window = user32::MainWindow();
		if (Leave() && window)
			user32::Post(user32::ToHandle(window), WM_KEYDOWN, VK_ESCAPE, 1 | 1 << 16);
		return;
	}
	s.clock.Wait();
	auto& p = s.packet;
	p.aliases.clear();
	p.entities.clear();
	p.removed.clear();
	p.bones.clear();
	p.mists.clear();
	p.lines.clear();
	p.prompts.clear();
	p.rings.clear();
	p.glows.clear();
	p.gestures.clear();
	p.tricons.clear();
	p.shapes.clear();
	p.shape_count = 0;
	p.strands.clear();
	p.strand_count = 0;
	p.plates.clear();
	p.labels.clear();
	p.textures.clear();
	p.quads.clear();
	p.rain.clear();
	p.gloom = 0;
	p.balloons.clear();
	p.arenas.clear();
	p.footprints.clear();
	p.asked = s.step.flags;
	s.pixels.clear();
	auto& head = p.header;
	head = {};
	head.magic = wire::kPresentMagic;
	head.frame = ++s.frame;
	head.clock = Now() / 1e9;
	head.width = width;
	head.height = height;
	{
		std::lock_guard<std::mutex> lock(s.cursorMutex);
		head.cursor_sets = s.sets;
		head.cursor_x = user32::Input().mouseX;
		head.cursor_y = user32::Input().mouseY;
	}

	Snapshot(p);
#ifdef BW1_BRIDGE_CHECK
	Check(p);
#endif
	s.enteredGame |= (head.flags & wire::kPresentInGame) != 0;
	head.entity_count = p.entities.size();
	head.removed_count = p.removed.size();
	head.mist_count = p.mists.size();
	head.line_count = p.lines.size();
	head.prompt_count = p.prompts.size();
	head.ring_count = p.rings.size();
	head.glow_count = p.glows.size();
	if (s.step.flags & wire::kStepPicture)
		s.Picture(texture, w, h, x, y, width, height);
	// The records that came later into the protocol, for those who ask for them.
	auto last = [&](uint32_t asked, uint32_t follows, auto& records, uint32_t& count)
	{
		if (!(s.step.flags & asked))
			records.clear();
		else
			head.flags |= follows;
		return iovec{&count, s.step.flags & asked ? sizeof(count) : 0};
	};
	uint32_t gestures = p.gestures.size(), tricons = p.tricons.size();
	uint32_t plates = p.plates.size(), labels = p.labels.size(), balloons = p.balloons.size();
	uint32_t arenas = p.arenas.size();
	uint32_t footprints = p.footprints.size();
	uint32_t textures = p.textures.size(), quads = p.quads.size(), rain = p.rain.size();
	auto     gestureCount = last(wire::kStepGestures, wire::kPresentGestures, p.gestures, gestures);
	auto     triconCount = last(wire::kStepTricons, wire::kPresentTricons, p.tricons, tricons);
	auto     shapeCount = last(wire::kStepShapes, wire::kPresentShapes, p.shapes, p.shape_count);
	auto     strandCount = last(wire::kStepStrands, wire::kPresentStrands, p.strands, p.strand_count);
	auto     plateCount = last(wire::kStepOverlay, wire::kPresentOverlay, p.plates, plates);
	auto     labelCount = last(wire::kStepOverlay, wire::kPresentOverlay, p.labels, labels);
	auto     textureCount = last(wire::kStepEffects, wire::kPresentEffects, p.textures, textures);
	auto     quadCount = last(wire::kStepEffects, wire::kPresentEffects, p.quads, quads);
	auto     rainCount = last(wire::kStepEffects, wire::kPresentEffects, p.rain, rain);
	iovec    gloom = {&p.gloom, s.step.flags & wire::kStepEffects ? sizeof(p.gloom) : 0};
	auto     balloonCount = last(wire::kStepBalloons, wire::kPresentBalloons, p.balloons, balloons);
	auto     arenaCount = last(wire::kStepArenas, wire::kPresentArenas, p.arenas, arenas);
	auto     footprintCount = last(wire::kStepFootprints, wire::kPresentFootprints, p.footprints, footprints);
	iovec parts[] = {{&head, sizeof(head)}, Part(p.aliases), Part(p.entities), Part(p.removed), Part(p.bones),
	                 Part(p.mists),         Part(p.lines),   Part(p.prompts),  Part(p.rings),   Part(p.glows),
	                 Part(s.pixels),        gestureCount,    Part(p.gestures), triconCount,     Part(p.tricons),
	                 shapeCount,            Part(p.shapes),  strandCount,      Part(p.strands),
	                 plateCount,            Part(p.plates),  labelCount,       Part(p.labels),
	                 textureCount,          Part(p.textures), quadCount,       Part(p.quads),
	                 rainCount,             Part(p.rain),     gloom,           balloonCount,    Part(p.balloons),
	                 arenaCount,            Part(p.arenas),
	                 footprintCount,        Part(p.footprints)};
	if (!s.Send(parts, std::size(parts)))
		return s.Stop();
	s.Next();
}
} // namespace bw1::bridge
