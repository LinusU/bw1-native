#pragma once

class LH3DCreature;
class LH3DObject;

namespace bw1::bridge
{
// Reports something the game is about to draw that belongs to no list of objects, such as the eyes
// of a creature or the boat of the missionaries. The build puts the calls into its own copies of the
// sources that draw such things: see CMakeLists.txt.
void Extra(LH3DObject* object, const LH3DCreature* owner = nullptr, int part = 0);
} // namespace bw1::bridge
