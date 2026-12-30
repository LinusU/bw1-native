#pragma once

struct HQMIXER__;
class LH3DCreature;
class LH3DObject;
class Leash;
class LHOSFile;
struct LH3DColor;
struct LH3DHair;
struct LH3DMaterial;
struct LH3DSprite;
struct LHMatrix;
struct LHPoint;
struct LHRegion;
struct VillagerName;

namespace bw1::bridge
{
// Reports something the game is about to draw that belongs to no list of objects, such as the eyes
// of a creature or the boat of the missionaries. The build puts the calls into its own copies of the
// sources that draw such things: see CMakeLists.txt.
void Extra(LH3DObject* object, const LH3DCreature* owner = nullptr, int part = 0);
// The collar of the temple's leash of this index, which the game has just turned. The three are
// one file, so the renderer is told which strip of the leash's picture each has.
void Collar(LH3DObject* object, int leash);
// Reports a symbol for what the camera does, which the game has just drawn at the hand.
void Symbol(const LH3DSprite& sprite);
// Report a hair and a rope that the game is drawing. The hair's colour has the creature's in it.
void Hair(const LH3DHair& hair, unsigned long colour, float half_width);
void Rope(Leash& rope);
// Changes the size of the game's screen to that of BW1_BRIDGE_SCREEN=<width>x<height>, if it is set.
void Screen(unsigned long& width, unsigned long& height);
// Instead of the game sleeping while a sound that it stops gets quieter. In qmixer.cpp.
void FadeOut(HQMIXER__* mixer, unsigned long channel, unsigned long milliseconds);

// The camera, in camera.cpp.

// A demonstration with the hand starts: reads it all, and leaves the file as it was.
void Demonstration(LHOSFile& file);
// Puts the cursor and the camera where the demonstration has them this many milliseconds after its
// start, which mostly is between two of its records.
void Demonstrate(unsigned long time);
// The frame is drawn. What comes next can already move the camera for the one after it.
void Drawn();
// In place of the time that the camera takes to its destination, while the player pulls it there with a
// button held, or has just turned the wheel. The original's 0.3 s make it trail the mouse by half of
// that, and by up to four times as much where it is pushed: held back by the land, or the edge of where
// it may go.
float FlyTime(float time, bool held, bool wheel, bool pushed, const LHPoint& now, const LHPoint& destination,
              float distance, float dt, float& since, float accelerate);

// The game's effects, in effects.cpp. A sprite that it is drawing, facing the camera or lying flat,
// and one that lies along a matrix.
void Sprite(const LH3DSprite& sprite);
void SpriteOn(const LH3DSprite& sprite, const LHMatrix& matrix, bool upright);
// That the sprite drawn last has been sent otherwise.
void Forget(const LH3DSprite& sprite);
// Triangles that it is drawing in the world. There are `stride` colours for each point, of which
// the first is used.
void Triangles(long points, const LHPoint* positions, const LH3DColor* colours, int stride, const float* uvs,
               long triangles, const long* indices, const LH3DMaterial* material, float v_scroll = 0);

// A square of rain that the game is drawing, and the weather's darkness where the camera looks.
void Rain(float x, float ground, float z, int alpha, float height);

// What is written on the screen, in overlay.cpp. Places are in pixels of it.

// A word of a subtitle.
void Word(const wchar_t* word, float x, float width, float y, float size, const LH3DColor& colour,
          const LHRegion& region);
// A mouse button or key to press, and what for. The place is before it is put to one side of the hand.
struct PromptPlace
{
	int   x, y;
	bool  left;
	float icon, width, text, text_size;
};
void Prompt(const PromptPlace& place, int mode, int button, int mouse, const wchar_t* key, const wchar_t* text,
            int align, int size, unsigned long colour, unsigned long tint);
// In place of the functions of SetupThing, which they call.
void DrawTextA(int x, int y, int width, int justify, wchar_t* text, int size, LH3DColor* colour, int length);
void DrawBox(int left, int top, int right, int bottom, unsigned long left_top, unsigned long right_top,
             unsigned long right_bottom, unsigned long left_bottom, unsigned long use_alpha, unsigned long adjust);
void DrawBevBox(int left, int top, int right, int bottom, int style, int thickness, int outline, unsigned long colour);
// That the game is paused, slow or fast. The letters have their middle at the height given.
void Paused(const wchar_t* text, float distance, float fade, int middle);
// The name of a villager, or what he does.
void Name(const VillagerName& name);
// What rises from the land: how far a creature has learned something, what a sacrifice was worth.
void Text(const wchar_t* text, float x, float y, float size, const LH3DColor& colour);
// What a signpost or a creature says: the balloon, and while there is a Rows, all that
// GatheringText::DrawTextA() writes.
void Balloon(float left, float top, float right, float bottom, float corner, float tail, bool tail_on_right,
             unsigned long colour, bool above, bool below);
struct Rows
{
	Rows();
	~Rows();
};
void Row(const wchar_t* text, int count, float x, float y, float size, const LH3DColor& top, const LH3DColor& bottom,
         bool centred);
} // namespace bw1::bridge
