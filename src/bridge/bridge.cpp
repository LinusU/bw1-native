// One game presentation per request on a private inherited Unix stream. The
// guest can never get ahead of Unreal, even when it is held for a comparison.
#include "bridge.h"
#include "gpu.h"
#include "headless.h"
#include "user32_internal.h"

#include <sys/socket.h>
#include <unistd.h>
#include <atomic>
#include <climits>
#include <mutex>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// The game's x86 layout checks are disabled in compat/include/assert.h.
// These sizes belong to the transport and must be checked on the host.
#undef static_assert
static_assert(sizeof(bw1::wire::Step) == 40 && sizeof(bw1::wire::Event) == 20);
static_assert(sizeof(bw1::wire::Present) == 428 && sizeof(bw1::wire::Entity) == 84);
static_assert(sizeof(bw1::wire::Bones) == 16 && sizeof(bw1::wire::Mist) == 40);
static_assert(sizeof(bw1::wire::Line) == 520 && sizeof(bw1::wire::Prompt) == 296 && sizeof(bw1::wire::Ring) == 20);
namespace bw1::bridge
{
namespace
{
struct Connection
{
	std::atomic<int>         fd{-1};
	std::mutex               cursorMutex;
	unsigned                 hz = 60;
	unsigned                 frame = 0;
	uint64_t                 sets = 0;
	int                      cursorX = 0, cursorY = 0;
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
		auto* refresh = getenv("BW1_BRIDGE_HZ");
		if (refresh)
			hz = atoi(refresh);
		char* end;
		long  n = strtol(socket, &end, 10);
		int   yes = 1;
		if (!Headless() || FrameReplay::Get() || n < 0 || n > INT_MAX || !*socket || *end || !hz || hz > 1000 ||
		    setsockopt(n, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof(yes)) != 0)
		{
			fprintf(stderr, "bw1: invalid native bridge launch\n");
			std::abort();
		}
		fd = (int)n;
	}

	void Stop()
	{
		close(fd);
		fd = -1;
		step = {};
		events.clear();
		if (auto* window = user32::MainWindow())
			user32::Post(user32::ToHandle(window), WM_SYSCOMMAND, SC_CLOSE, 0);
	}

	bool Transfer(void* bytes, size_t count, bool write)
	{
		auto* p = static_cast<uint8_t*>(bytes);
		while (count)
		{
			ssize_t n = write ? ::send(fd, p, count, 0) : ::recv(fd, p, count, 0);
			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0)
				return false;
			p += n;
			count -= n;
		}
		return true;
	}

	void Next()
	{
		if (!Transfer(&step, sizeof(step), false) || step.magic != 0x31515742 ||
		    step.input_count > 65536 - events.size())
			return Stop();
		if (step.flags & 2)
		{
			// The first-run profile dialog loops until a player responds and
			// ignores SC_CLOSE. No game is running to autosave at this point.
			if (!enteredGame)
			{
				std::fflush(nullptr);
				std::_Exit(0);
			}
			return Stop();
		}
		// A loading screen can present more than once between message pumps.
		// Keep the earlier edges until the UI thread consumes them.
		if (!step.input_count)
			return;
		auto pending = events.size();
		events.resize(pending + step.input_count);
		if (!Transfer(events.data() + pending, step.input_count * sizeof(wire::Event), false))
			Stop();
	}

	template <typename T> bool Send(std::vector<T>& data)
	{
		return Transfer(data.data(), data.size() * sizeof(T), true);
	}
};

Connection& State()
{
	static Connection* state = new Connection;
	return *state;
}
} // namespace

bool Active()
{
	return State().fd >= 0;
}
const wire::Step& Request()
{
	return State().step;
}

void PumpInput(void (*send)(const FrameReplay::Event&, unsigned, void*), void* window)
{
	auto& s = State();
	if (!s.step.magic)
		s.Next();
	constexpr const char* kinds[] = {"", "move", "relative", "button", "wheel", "key", "focus"};
	for (const auto& event : s.events)
	{
		if (event.kind == 0 || event.kind >= std::size(kinds))
			return s.Stop();
		send({s.frame, kinds[event.kind], event.a, event.b, event.c, event.d}, s.hz, window);
	}
	s.events.clear();
}

void CursorSet(int x, int y)
{
	auto&                       s = State();
	std::lock_guard<std::mutex> lock(s.cursorMutex);
	s.cursorX = x;
	s.cursorY = y;
	s.sets++;
}

void Present(SDL_GPUTexture* texture, int w, int h, int x, int y, int width, int height)
{
	auto& s = State();
	if (!s.step.magic)
		s.Next();
	if (s.fd < 0)
		return;
	auto& p = s.packet;
	p.aliases.clear();
	p.entities.clear();
	p.mists.clear();
	p.poses.clear();
	p.lines.clear();
	p.prompts.clear();
	p.rings.clear();
	p.glows.clear();
	auto& head = p.header;
	head = {};
	head.magic = 0x31505742;
	head.frame = ++s.frame;
	head.virtual_s = double(s.frame) / s.hz;
	head.width = width;
	head.height = height;
	{
		std::lock_guard<std::mutex> lock(s.cursorMutex);
		head.cursor_sets = s.sets;
		head.cursor_x = s.cursorX;
		head.cursor_y = s.cursorY;
	}

	// Overlap the GPU copy with gathering world state. Modern view normally
	// skips the GPU transfer and the full-size pixel buffer entirely.
	auto* copy = (s.step.flags & 1) ? gpu::DownloadBegin(texture, w, h) : nullptr;
	Snapshot(p, s.step);
	s.enteredGame |= (head.flags & 2) != 0;
	head.entity_count = p.entities.size();
	head.mist_count = p.mists.size();
	head.line_count = p.lines.size();
	head.prompt_count = p.prompts.size();
	head.ring_count = p.rings.size();
	head.glow_count = p.glows.size() / 3;
	s.pixels.clear();
	if (copy)
	{
		struct Crop
		{
			int                   w, x, y, width, height;
			std::vector<uint8_t>& pixels;
		} crop{w, x, y, width, height, s.pixels};
		auto grab = [](const void* src, size_t, void* user) {
			auto& c = *static_cast<Crop*>(user);
			c.pixels.resize((size_t)c.width * c.height * 4);
			for (int row = 0; row < c.height; ++row)
			{
				auto* from = (const uint8_t*)src + ((row + c.y) * c.w + c.x) * 4;
				auto* to = c.pixels.data() + row * c.width * 4;
				memcpy(to, from, c.width * 4);
				for (int i = 3; i < c.width * 4; i += 4)
					to[i] = 255;
			}
		};
		if (x < 0 || y < 0 || width <= 0 || height <= 0 || x + width > w || y + height > h)
			gpu::DownloadCancel(copy);
		else if (gpu::DownloadFinish(copy, true, grab, &crop) == 1)
			head.flags |= 1;
	}
	if (!s.Transfer(&head, sizeof(head), true) || !s.Send(p.aliases) || !s.Send(p.entities) || !s.Send(p.mists) ||
	    !s.Send(p.poses) || !s.Send(p.lines) || !s.Send(p.prompts) || !s.Send(p.rings) || !s.Send(p.glows) ||
	    !s.Send(s.pixels))
		return s.Stop();
	s.Next();
}
} // namespace bw1::bridge
