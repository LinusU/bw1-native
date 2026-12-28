// The camera where our frames need more than the original's gave.

// The game's x86 layout checks are disabled in compat/include/assert.h.
#include <assert.h>
#undef static_assert
#include "bridge.h"
#include "extra.h"

#include "Lionhead/LH3DLib/development/LH3DTech.h"

namespace bw1::bridge
{
namespace
{
bool    drawnValid = false;
LHPoint drawnEye, drawnFocus;

} // namespace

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
} // namespace bw1::bridge
