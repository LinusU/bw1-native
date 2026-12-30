// The camera where our frames need more than the original's gave: the demonstrations with the hand,
// and how closely the land follows it.

// The game's x86 layout checks are disabled in compat/include/assert.h.
#include <assert.h>
#undef static_assert
#include "bridge.h"
#include "extra.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

#include "Black/Camera.h"
#include "Black/CameraModeNew3.h"
#include "Black/Game.h"
#include "Black/Interface.h"
#include "Black/InterfaceMessageBuffer.h"
#include "Lionhead/LH3DLib/development/LH3DDivers.h"
#include "Lionhead/LH3DLib/development/LH3DTech.h"
#include "Lionhead/LHLib/ver5.0/LHSystem.h"

namespace bw1::bridge
{
namespace
{
// A demonstration is a recording of somebody playing, with a place for the cursor and the camera
// for each frame that they saw: every 20 to 100 ms.
struct Key
{
	float time;
	float value[8]; // The cursor in fractions of the picture, the camera and what it looks at.
};
std::vector<Key> cursor, view; // The first two values and the other six change at times of their own.
// Nothing was recorded while nothing moved. What comes after a pause then starts this late.
constexpr float kLongest = 150;

// Between the two of `keys` around `time`, on a curve through them and their neighbours.
bool Between(const std::vector<Key>& keys, float time, int from, int to, float* out)
{
	if (keys.empty())
		return false;
	auto next = std::upper_bound(keys.begin(), keys.end(), time, [](float t, const Key& k) { return t < k.time; });
	if (next == keys.begin() || next == keys.end())
	{
		auto& key = next == keys.end() ? keys.back() : *next;
		std::copy(key.value + from, key.value + to, out);
		return true;
	}
	auto& b = *next;
	auto& a = next[-1];
	auto& before = next - 1 == keys.begin() ? a : next[-2];
	auto& after = next + 1 == keys.end() ? b : next[1];
	float start = (std::max)(a.time, b.time - kLongest), span = b.time - start;
	float t = std::clamp((time - start) / span, 0.f, 1.f);
	for (int i = from; i < to; i++)
	{
		float slope = (b.value[i] - a.value[i]) / span;
		// How fast it passes a key: the mean of both sides, but it stops where it turns back, so
		// that it never overshoots.
		auto pass = [&](const Key& k0, const Key& k1, const Key& k2) {
			float s0 = k1.time > k0.time ? (k1.value[i] - k0.value[i]) / (std::max)(k1.time - k0.time, 1.f) : 0;
			float s1 = k2.time > k1.time ? (k2.value[i] - k1.value[i]) / (std::max)(k2.time - k1.time, 1.f) : 0;
			if (s0 * s1 <= 0)
				return 0.f;
			float mean = (s0 + s1) / 2, limit = 3 * (std::min)(std::fabs(s0), std::fabs(s1));
			return std::clamp(mean, -limit, limit);
		};
		float m0 = pass(before, a, b) * span, m1 = pass(a, b, after) * span, d = slope * span;
		out[i - from] = a.value[i] + t * (m0 + t * (3 * d - 2 * m0 - m1 + t * (m0 + m1 - 2 * d)));
	}
	return true;
}

// How long the camera is the wheel's after a notch, in seconds. It is there well before.
constexpr float kWheelLasts = 0.4f;

bool    drawnValid = false;
LHPoint drawnEye, drawnFocus;

} // namespace

void Demonstration(LHOSFile& file)
{
	cursor.clear();
	view.clear();
	std::vector<GInterfaceMessageRecord> records;
	GInterfaceMessageRecord              record;
	size_t                               read = 0;
	while (file.Read(&record, sizeof(record), &read), read == sizeof(record))
		records.push_back(record);
	file.Seek(0, LH_SEEK_BEGIN, nullptr);
	if (records.empty())
		return;
	auto first = records[0].RenderTime;
	// What the mouse did during a frame was all recorded at its end.
	float last = 0;
	for (size_t i = 0; i < records.size();)
	{
		size_t end = i;
		while (end < records.size() && records[end].RenderTime == records[i].RenderTime)
			++end;
		float time = float(int32_t(records[i].RenderTime - first));
		float start = (std::max)(last, time - kLongest);
		for (size_t j = i; j < end; j++)
		{
			auto& r = records[j];
			// The others, such as a throw, leave the cursor alone.
			if (r.Message == INTERFACE_MESSAGE_TYPES_0)
				cursor.push_back({start + (time - start) * float(j + 1 - i) / float(end - i),
				                  {r.ScreenPercentX, r.ScreenPercentY}});
		}
		auto& r = records[end - 1];
		auto &eye = r.CameraPos, &focus = r.CameraFocus;
		view.push_back({time, {0, 0, eye.x, eye.y, eye.z, focus.x, focus.y, focus.z}});
		last = time;
		i = end;
	}
}

void Demonstrate(unsigned long time)
{
	float at[2], v[6];
	if (Between(cursor, float(time), 0, 2, at))
	{
		LHCoord place;
		LH3DWideScreen::GetScreenPos(at[0], at[1], &place);
		LHSys.mouse.SetPosition(&place);
	}
	if (Between(view, float(time), 2, 8, v))
	{
		LHPoint eye(v[0], v[1], v[2]), focus(v[3], v[4], v[5]);
		GGame::g_game->GetCamera()->SetPositionAndFocus(eye, focus);
		LH3DTech::UpdateCamera(eye, focus);
	}
}

void Drawn()
{
	drawnEye = LH3DTech::g_camera.pos;
	drawnFocus = LH3DTech::g_camera.foc;
	drawnValid = true;
}

void DrawnCamera(float* eye, float* focus)
{
	auto& e = drawnValid ? drawnEye : LH3DTech::g_camera.pos;
	auto& f = drawnValid ? drawnFocus : LH3DTech::g_camera.foc;
	drawnValid = false;
	eye[0] = e.x, eye[1] = e.y, eye[2] = e.z;
	focus[0] = f.x, focus[1] = f.y, focus[2] = f.z;
}

float FlyTime(float time, bool held, bool wheel, bool pushed, const LHPoint& now, const LHPoint& destination,
              float distance, float dt, float& since, float accelerate)
{
	static float   current = 0, sinceBefore = 0, sinceWheel = kWheelLasts;
	static bool    before = false;
	static LHPoint last(0, 0, 0);
	static const bool original = getenv("BW1_BRIDGE_EASING") != nullptr;
	bool rested = now.GetDistanceSq(last) < distance * distance * 0.0004f;
	last = destination;
	// A flight that starts, such as to the temple, is not the wheel's.
	sinceWheel = wheel ? 0 : since < sinceBefore ? kWheelLasts : sinceWheel + dt;
	sinceBefore = since;
	bool wheeled = sinceWheel < kWheelLasts;
	if ((!held && !wheeled) || original)
	{
		before = false;
		return time;
	}
	// A notch is a leap, which the camera is not at the end of when it starts from rest.
	bool arrived = now.GetDistanceSq(destination) < distance * distance * 0.0004f || (wheel && rested);
	// Still on its way from something else, such as a flight to where the player clicked, it must not
	// jump to the end of that.
	if (!before)
		current = arrived ? 0 : time;
	before = true;
	// The original also makes it slow for 1.5 s after a flight or a cutscene.
	if (arrived)
		since = (std::max)(since, accelerate + 0.001f);
	// Where the land, or the edge of where it may go, holds it back, the destination can jump. With
	// the wheel it always does.
	current = (std::max)(current - dt, pushed || wheeled ? 0.1f : 0.f);
	// The game's easing swings when it has only a few frames for it.
	return current < dt * 3 ? 0 : (std::min)(current, time);
}
} // namespace bw1::bridge
