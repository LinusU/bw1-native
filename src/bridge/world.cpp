// What the renderer needs to know of the land besides its objects, and what is on the screen.
#include "bridge.h"
#include "extra.h"
#include "scene.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

#include "Black/AnimatedGesture.h"
#include "Black/ControlHand.h"
#include "Black/DisplayGesture.h"
#include "Black/Game.h"
#include "Black/HelpSystem.h"
#include "Black/HelpText.h"
#include "Black/LandAlignement.h"
#include "Black/Landscape.h"
#include "Black/Mist.h"
#include "Black/PSysGesture.h"
#include "Black/alexmfc.h"
#include "Black/camerahelp.h"
#include "Lionhead/LH3DLib/development/InfluenceCircle.h"
#include "Lionhead/LH3DLib/development/LH3DDivers.h"
#include "Lionhead/LH3DLib/development/LH3DFade.h"
#include "Lionhead/LH3DLib/development/LH3DHair.h"
#include "Lionhead/LH3DLib/development/LH3DMesh.h"
#include "Lionhead/LH3DLib/development/LH3DMist.h"
#include "Lionhead/LH3DLib/development/LH3DSky.h"
#include "Lionhead/LH3DLib/development/LH3DSprite.h"
#include "Lionhead/LH3DLib/development/LH3DTech.h"
#include "Lionhead/LH3DLib/development/Leash.h"

namespace bw1::bridge
{
namespace
{
void Point(float* out, const LHPoint& p)
{
	out[0] = p.x;
	out[1] = p.y;
	out[2] = p.z;
}

void Tint(float* rgb, LH3DColor c, int day)
{
	rgb[0] = powf(c.r / float(day >> 16), 2.2f);
	rgb[1] = powf(c.g / float((day >> 8) & 255), 2.2f);
	rgb[2] = powf(c.b / float(day & 255), 2.2f);
	float l = 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
	for (int i = 0; i < 3; i++)
		rgb[i] = l > 0 ? rgb[i] / l : 1;
}

template <size_t N> void Text(uint16_t (&out)[N], const wchar_t* s)
{
	if (!s)
		return;
	size_t pos = 0;
	while (*s && pos + 1 < N)
	{
		if (s[0] == '$' && s[1] == 'm' && s[2] >= '0' && s[2] <= '9')
		{
			s += 2;
			while (*s >= '0' && *s <= '9')
				s++;
		}
		else
			out[pos++] = *s++;
	}
}

void Hud(Packet& p, GGame& game)
{
	auto& h = p.header;
	h.bars = std::clamp(LH3DWideScreen::g_fvalue, 0.f, 1.f);
	if (auto* t = game.help_system ? game.help_system->GetHelpText() : nullptr)
	{
		h.text_box[0] = t->Region.start.x;
		h.text_box[1] = t->Region.start.y;
		h.text_box[2] = t->Region.end.x;
		h.text_box[3] = t->Region.end.y;
		float scale = 1;
		for (int i = 0; i < 4; i++)
		{
			auto& src = t->Lines[(t->CurrentLine + 2 * HELP_TEXT_NUM_LINES - i) % HELP_TEXT_NUM_LINES];
			if (!src.Text)
				break;
			wire::Line line{};
			Text(line.text, src.Text);
			auto  rgb = src.Colour;
			float alpha = i ? 255 * scale - 20 : 255 * std::clamp(t->ScrollProgress, 0.f, 1.f);
			line.color = (uint32_t(alpha) << 24) | (rgb.r << 16) | (rgb.g << 8) | rgb.b;
			line.size = 20 * scale;
			p.lines.push_back(line);
			scale *= i ? 0.93f : 0.86f;
		}
	}
	for (auto* icon = KMIcon::First; icon && p.prompts.size() < 4; icon = icon->Next)
	{
		wire::Prompt q{};
		q.flags = icon->Align;
		q.x = icon->X;
		q.y = icon->Y;
		if (q.flags & KEYALIGN_AUTO_SIDE)
		{
			auto* hand = VisibleHand(game);
			if (!hand)
				continue;
			q.x += hand->ScreenPos.x;
			q.y += hand->ScreenPos.y;
			static bool left = false;
			if (q.x > 2 * h.width / 3)
				left = true;
			if (q.x < h.width / 3)
				left = false;
			q.left = left;
		}
		if (icon->AnimType == CH_ANIMTYPE_KEY)
		{
			q.flags |= 0x10000;
			q.mouse = CH_MOUSETYPE_NONE;
			if (!icon->Key)
				Text(q.text, reinterpret_cast<wchar_t*>(icon->MouseType));
			else
				Text(q.text, icon->Text);
		}
		else
		{
			Text(q.text, icon->Text);
			q.mode = icon->AnimType;
			q.button = icon->Key;
			q.mouse = icon->MouseType;
		}
		q.icon = icon->Size;
		q.color = icon->Colour1.GetColor();
		q.tint = icon->Colour2.GetColor();
		p.prompts.push_back(q);
	}
	float height = h.eye[1];
	if (height > 100)
		for (auto* r = InfluenceCircle::g_first; r; r = r->Next)
		{
			if (r->Dead || r->Player < 0 || r->Player >= INFLUENCE_CIRCLE_PLAYER_COUNT ||
			    !InfluenceCircle::g_b_valid[r->Player] || !(r->Radius > 0))
				continue;
			wire::Ring ring{};
			Point(ring.centre, r->Pos);
			ring.radius = r->Radius;
			ring.color = (InfluenceCircle::g_players_color[r->Player].GetColor() & 0xffffff) |
			             (uint32_t(height >= 200 ? 255 : (height - 100) * 1.2f) << 24);
			p.rings.push_back(ring);
		}
}

// What DisplayGesture::Draw shows.
void Gestures(Packet& p)
{
	float fade = DisplayGestures::Fade * 255;
	if (fade < 1)
		return;
	float width = LHSys.screen.width;
	// The game draws them ten metres in front of the camera.
	float metre = width * .5f / tanf(LH3DTech::g_camera.fov * .5f) / 10;
	auto& all = DisplayGestures::Gestures;
	for (int i = 0; i < all.Size; i++)
	{
		auto& g = *all.Data[i];
		if (!g.Gesture || g.Gesture->Points.Size == 0)
			continue;
		auto x = [&](float at) { return g.TopLeft.x + (g.BottomRight.x - g.TopLeft.x) * at; };
		auto y = [&](float at) { return g.TopLeft.y + (g.BottomRight.y - g.TopLeft.y) * at; };
		wire::Gesture out{};
		out.type = g.Type;
		out.leash = g.Leash;
		out.spell = g.Leash != LEASH_TYPE_NONE ? -1 : g.SpellSeed;
		for (int shift = 0; shift < 32; shift += 8)
			out.colour |= (((g.Colour >> shift & 255) * (uint32_t)fade) >> 8) << shift;
		out.shape[0] = x(.5f);
		out.shape[1] = y(.5f);
		out.shape[2] = .2f * metre;
		float phases[] = {g.Phase, g.Phase - .9f}; // A new dot starts before the last is gone.
		for (int dot = 0; dot < 2; dot++)
		{
			float phase = phases[dot], middle = phase * 2 - 1;
			if (phase < 0)
				continue;
			LHPoint at;
			g.Gesture->GetPointAtFrac(phase, &at);
			out.dots[dot][0] = x(at.x);
			out.dots[dot][1] = y(at.z);
			out.dots[dot][2] = .1f * metre;
			out.dots[dot][3] = (1 - middle * middle) * DisplayGestures::Fade * (g.DotColour >> 24) / 255.f;
		}
		out.above[0] = x(.5f);
		out.above[1] = y(-.5f);
		out.above[2] = (g.Leash != LEASH_TYPE_NONE ? .15f : .12f) * metre;
		p.gestures.push_back(out);
	}
}

// What Symbol(), Hair() and Rope() have got since the last frame.
std::vector<wire::Tricon> symbols;
std::vector<uint8_t>      strands;
uint32_t                  strand_count;

template <class T> void Put(std::vector<uint8_t>& out, const T& value)
{
	auto* bytes = reinterpret_cast<const uint8_t*>(&value);
	out.insert(out.end(), bytes, bytes + sizeof(value));
}

// Whether the player has to see the game's own picture, because the renderer has nothing for what is
// on it.
bool PictureOnly(GGame& game)
{
	// Loading screens, logos and the front end present frames of their own, outside of the game's loop.
	static uint32_t looped = 0;
	bool            aside = game.data.FrameCount == looped;
	looped = game.data.FrameCount;
	return aside ||
	       // The temple's rooms, the vision in a falling spell.
	       game.ViewMode != GAME_VIEW_MODE_WORLD ||
	       // A film, also while it fades away over the land.
	       game.VideoPlayer ||
	       // A dialog, which the game draws over the land, and the one that it replaces.
	       SetupBox::GetCurrentActiveBox() || SetupBox::GetCurrentFadeBox() ||
	       // The land behind a colour: scripts, and the way in and out of the temple.
	       LH3DFade::g_color.a;
}
} // namespace

void Symbol(const LH3DSprite& sprite)
{
	auto& view = LH3DTech::g_info_transform;
	// As LH3DSprite::Draw() does it. InvHalfTanFovY is the one across, in spite of its name.
	auto along = [&](int axis)
	{
		auto* m = &LH3DTech::g_world_to_camera.GetVectorX().x + axis;
		return m[0] * sprite.pos.x + m[3] * sprite.pos.y + m[6] * sprite.pos.z + m[9];
	};
	float z = along(2);
	if (z <= view.NearClip)
		return;
	wire::Tricon out{};
	out.frame = sprite.Frame;
	out.frames_per_row = sprite.FramesPerRow;
	out.x = (1 + along(0) * view.InvHalfTanFovY / z) * view.HalfRes.x;
	out.y = (1 - along(1) * view.InvHalfTanFovX / z) * view.HalfRes.y;
	out.size = 2 * sprite.Size * view.InvHalfTanFovY / z * view.HalfRes.x;
	out.angle = sprite.angle;
	out.colour = LH3DColor(sprite.colour).GetColor();
	symbols.push_back(out);
}

void Hair(const LH3DHair& hair, unsigned long colour, float half_width)
{
	// The creature in its room in the temple is not on the land.
	if (!GGame::g_game || GGame::g_game->ViewMode != GAME_VIEW_MODE_WORLD)
		return;
	uint32_t points = hair.Group->NumSegments;
	Put(strands, wire::Strand{0, half_width, 0, .25f, 0, points});
	for (uint32_t i = 0; i < points; i++)
		Put(strands, wire::StrandPoint{{hair.Points[i].x, hair.Points[i].y, hair.Points[i].z}, (uint32_t)colour});
	strand_count++;
}

void Rope(Leash& rope)
{
	// The numbers are those of Leash::Draw(). The ends are where it is held, and see-through.
	Put(strands, wire::Strand{1, rope.Radius, rope.TextureV1, rope.TextureV0, rope.TextureScale * .25f / 5,
	                          LEASH_NODE_COUNT + 2});
	for (int i = -1; i <= LEASH_NODE_COUNT; i++)
	{
		auto at = rope.GetNodePoint(i);
		Put(strands, wire::StrandPoint{{at.x, at.y, at.z}, (uint32_t)rope.GetNodeColour(i).GetColor()});
	}
	strand_count++;
}

bool Leave()
{
	static uint32_t looped = 0;
	auto*           game = GGame::g_game;
	if (!LHSys.GetTerminate() || !game || game->GameMode != GAME_MODE_RUNNING)
		return false;
	// The logo turns outside of the game's loop, which is where the game closes.
	bool aside = game->data.FrameCount == looped;
	looped = game->data.FrameCount;
	if (aside)
		return true;
	// The game saves as it closes, which it never does during a cutscene, so it waits for the end of
	// it. This is how it leaves the land without saving. GGame::Loop makes it GAME_MODE_QUITTING
	// afterwards, because it is to terminate, and everything else closes as always.
	if (game->help_system && game->help_system->IsInScriptWideScreen())
		game->GameMode = GAME_MODE_LOAD_GAME;
	return false;
}

void Snapshot(Packet& p)
{
	auto& h = p.header;
	auto* game = GGame::g_game;
	p.tricons.swap(symbols);
	symbols.clear();
	p.strands.swap(strands);
	strands.clear();
	p.strand_count = std::exchange(strand_count, 0);
	if (!game || !LH3DMesh::g_pack || !GLandscape::Filename[0])
	{
		h.flags |= wire::kPresentPictureOnly;
		return;
	}
	h.flags |= wire::kPresentInGame;
	if (PictureOnly(*game))
		h.flags |= wire::kPresentPictureOnly;
	Scene(p, *game);
	snprintf(h.land, sizeof(h.land), "%s", GLandscape::Filename);
	auto& cam = LH3DTech::g_camera;
	Point(h.eye, cam.pos);
	Point(h.focus, cam.foc);
	h.fov = cam.fov;
	h.near_plane = LH3DTech::GetNearClipping();
	h.hour = GLandAlignement::VisualTime;
	h.night = LH3DSky::NIGHT_FULL_TIME;
	h.dusk_start = LH3DSky::DUSK_START_TIME;
	h.dusk_end = LH3DSky::DUSK_END_TIME;
	h.day = LH3DSky::DAY_FULL_TIME;
	h.moon = fabsf(1 - LH3DSky::moonphase / 3.14159265f);
	Tint(h.sky_tint, LH3DSky::topcol, 0xbfd3c5);
	Tint(h.light_tint, LH3DSky::lightcols[0], 0xfcf5e4);
	Hud(p, *game);
	Gestures(p);
	FOREACH_LH_LIST_HEAD(Mist, m, game->GameLists.mist)
	{
		if (p.mists.size() >= 1024)
			break;
		auto* g = m->MistObject.Get();
		if (!g || !(g->Scale > 0))
			continue;
		wire::Mist mist{};
		mist.id = 1u + m->CreationIndex;
		memcpy(mist.position, g->matrix.m + 9, sizeof(mist.position));
		mist.radius = 20 * g->Scale;
		mist.height = g->Flags & 2 ? g->Ratio : 1.f;
		for (int i = 0; i < 3; i++)
			mist.color[i] = ((m->Colour >> (16 - 8 * i)) & 255) / 255.f;
		mist.color[3] = (std::min)(g->Alpha, 255u) / 255.f;
		p.mists.push_back(mist);
	}
}
} // namespace bw1::bridge
