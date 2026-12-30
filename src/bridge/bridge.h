#pragma once

#include "native_wire.h"
#include <vector>

struct SDL_GPUTexture;

namespace bw1::bridge
{
// Reused between frames. The variable-size sections keep their on-wire order.
struct Packet
{
	wire::Present             header{};
	std::vector<uint8_t>      aliases;
	std::vector<wire::Entity> entities;
	std::vector<uint32_t>     removed;
	std::vector<uint8_t>      bones;
	std::vector<wire::Mist>   mists;
	std::vector<wire::Line>   lines;
	std::vector<wire::Prompt> prompts;
	std::vector<wire::Ring>   rings;
	std::vector<wire::Glow>   glows;
	std::vector<wire::Gesture> gestures;
	std::vector<wire::Tricon> tricons;
	std::vector<uint8_t>      shapes;
	uint32_t                  shape_count;
	std::vector<uint8_t>      strands;
	uint32_t                  strand_count;
	std::vector<wire::Plate>  plates;
	std::vector<wire::Label>  labels;
	std::vector<wire::FxTexture> textures;
	std::vector<wire::Quad>      quads;
	std::vector<wire::Rain>      rain;
	float                        gloom;
	std::vector<wire::Balloon> balloons;
	std::vector<wire::Arena>   arenas;
	std::vector<wire::Footprint> footprints;
	uint32_t                  asked; // The StepFlags of the step that this frame answers.
};

// Whether the other end is still there.
bool Active();
// Whether the game was started by the other end, and so runs on the bridge's clock until it exits.
bool Launched();
// The bridge's clock, in nanoseconds.
uint64_t Now();
// Unix time in microseconds. It is the real one, unless BW1_BRIDGE_DATE sets when the game starts.
int64_t WallTime();

// Hands the events of the steps received so far to `send`, in order.
void PumpInput(void (*send)(const wire::Event&, void*), void* window);
// The game has placed the cursor itself.
void CursorSet();
// Sends the frame that the game has just finished, and waits for the step to its next one. When the
// other end is gone it sees to it that the game closes.
void Present(SDL_GPUTexture* texture, int w, int h, int x, int y, int width, int height);
// Whether the frame that the game is at will be seen.
bool Watched();
void Snapshot(Packet& packet);
// Takes what the game has drawn of its effects since the last frame.
void Effects(Packet& packet);
// Takes what the game has written on the screen since the last frame.
void Overlay(Packet& packet);
// The camera that the last frame was drawn from.
void DrawnCamera(float* eye, float* focus);
// Ends a cutscene that keeps the game from closing. Returns whether the game waits for something
// else, which a key ends.
bool Leave();
} // namespace bw1::bridge
