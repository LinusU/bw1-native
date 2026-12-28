#pragma once

class LH3DObject;
struct LH3DPrimitive;

namespace bw1::bridge
{
struct Packet;

// Compares what the game itself draws with the entities that the host has. Only in builds with
// BW1_BRIDGE_CHECK, where every LH3DPrimitive::Draw...() starts with a call to Drew(), and
// LH3DMeshedObject::AddDrawing(), which may put off the drawing, with one to Queued().
void Drew(const LH3DPrimitive* primitive);
void Queued(const LH3DObject* object);
void Check(const Packet& packet);
} // namespace bw1::bridge
