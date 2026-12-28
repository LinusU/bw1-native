#pragma once

class LH3DCreature;
class LH3DObject;
struct LH3DSprite;

namespace bw1::bridge
{
// Reports something the game is about to draw that belongs to no list of objects, such as the eyes
// of a creature or the boat of the missionaries. The build puts the calls into its own copies of the
// sources that draw such things: see CMakeLists.txt.
void Extra(LH3DObject* object, const LH3DCreature* owner = nullptr, int part = 0);
// Reports a symbol for what the camera does, which the game has just drawn at the hand.
void Symbol(const LH3DSprite& sprite);
// Changes the size of the game's screen to that of BW1_BRIDGE_SCREEN=<width>x<height>, if it is set.
void Screen(unsigned long& width, unsigned long& height);
} // namespace bw1::bridge
