#pragma once

class CHand;
class GGame;

namespace bw1::bridge
{
struct Packet;

// The entities that changed since the previous frame, and the poses of this one.
void Scene(Packet& packet, GGame& game);
// The player's own hand, if the game shows it as a hand.
CHand* VisibleHand(GGame& game);
} // namespace bw1::bridge
