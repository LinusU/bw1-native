#pragma once

#include "frame_replay.h"
#include "native_wire.h"
#include <vector>

struct SDL_GPUTexture;
class GCamera;
struct LHPoint;

namespace bw1::bridge
{
// Reused between frames. The variable-size sections keep their on-wire order.
struct Packet
{
	wire::Present             header{};
	std::vector<uint8_t>      aliases, poses;
	std::vector<wire::Entity> entities;
	std::vector<wire::Mist>   mists;
	std::vector<wire::Line>   lines;
	std::vector<wire::Prompt> prompts;
	std::vector<wire::Ring>   rings;
	std::vector<float>        glows;
};

bool              Active();
const wire::Step& Request();
void              PumpInput(void (*send)(const FrameReplay::Event&, unsigned, void*), void* window);
void              CursorSet(int x, int y);
void              Present(SDL_GPUTexture* texture, int w, int h, int x, int y, int width, int height);
void              Snapshot(Packet& packet, const wire::Step& request);
} // namespace bw1::bridge
