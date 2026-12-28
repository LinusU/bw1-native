#pragma once

struct HQMIXER__;
class LH3DCreature;
class LH3DObject;
class Leash;
struct LH3DColor;
struct LH3DHair;
struct LH3DSprite;
struct LHRegion;

namespace bw1::bridge
{
// Reports something the game is about to draw that belongs to no list of objects, such as the eyes
// of a creature or the boat of the missionaries. The build puts the calls into its own copies of the
// sources that draw such things: see CMakeLists.txt.
void Extra(LH3DObject* object, const LH3DCreature* owner = nullptr, int part = 0);
// Reports a symbol for what the camera does, which the game has just drawn at the hand.
void Symbol(const LH3DSprite& sprite);
// Report a hair and a rope that the game is drawing. The hair's colour has the creature's in it.
void Hair(const LH3DHair& hair, unsigned long colour, float half_width);
void Rope(Leash& rope);
// Changes the size of the game's screen to that of BW1_BRIDGE_SCREEN=<width>x<height>, if it is set.
void Screen(unsigned long& width, unsigned long& height);
// Instead of the game sleeping while a sound that it stops gets quieter. In qmixer.cpp.
void FadeOut(HQMIXER__* mixer, unsigned long channel, unsigned long milliseconds);

// What is written on the screen, in overlay.cpp. Places are in pixels of it.

// A word of a subtitle.
void Word(const wchar_t* word, float x, float width, float y, float size, const LH3DColor& colour,
          const LHRegion& region);
// A mouse button or key to press, and what for. The place is before it is put to one side of the hand.
struct PromptPlace
{
	int   x, y;
	bool  left;
	float icon, width;
};
void Prompt(const PromptPlace& place, int mode, int button, int mouse, const wchar_t* key, const wchar_t* text,
            int align, int size, unsigned long colour, unsigned long tint);
} // namespace bw1::bridge
