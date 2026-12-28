#include "bridge.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include "bridge_camera.h"
#include "Black/Camera.h"
#include "Black/CameraModeNew3.h"
#include "Black/CameraHelp.h"
#include "Black/ControlHand.h"
#include "Black/Interface.h"
#include "Black/alexmfc.h"
#include "Black/Game.h"
#include "Black/HelpDudeControl.h"
#include "Black/MultiMapFixed.h"
#include "Lionhead/LH3DLib/development/CheveauxDeFeu.h"
#include "Black/Field.h"
#include "Black/FieldTypeInfo.h"
#include "Black/Intro.h"
#include "Black/PotInfo.h"
#include "Black/TownDesireInfo.h"
#include "Black/TownDesireFlags.h"
#include "Black/Whale.h"
#include "Lionhead/LH3DLib/development/LH3DEye.h"
#include "Lionhead/LH3DLib/development/SuperVillager.h"
#include "Black/HelpSystem.h"
#include "Black/HelpText.h"
#include "Lionhead/LH3DLib/development/LH3DAnim.h"
#include "Lionhead/LH3DLib/development/LH3DAnimatedObject.h"
#include "Lionhead/LH3DLib/development/LH3DDivers.h"
#include "Lionhead/LH3DLib/development/InfluenceCircle.h"
#include "Black/Game3DObject.h"
#include "Black/LandAlignement.h"
#include "Black/Landscape.h"
#include "Black/Mist.h"
#include "Black/Object.h"
#include "Black/ObjectInfo.h"
#include "Lionhead/LH3DLib/development/LH3DComplexObject.h"
#include "Lionhead/LH3DLib/development/LH3DSubMesh.h"
#include "Lionhead/LH3DLib/development/LH3DMist.h"
#include "Lionhead/LH3DLib/development/LH3DSky.h"
#include "Lionhead/LH3DLib/development/LH3DTech.h"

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

void Append(std::vector<uint8_t>& out, const void* bytes, size_t size)
{
	auto* b = static_cast<const uint8_t*>(bytes);
	out.insert(out.end(), b, b + size);
}

// The bridge resolves loose .l3d files with bw1_formats::Mesh::signature.
std::string Signature(LH3DMesh& mesh)
{
	std::string result;
	LHPoint *   first = nullptr, *last = nullptr;
	for (int i = 0; i < mesh.SubmeshCount; i++)
	{
		auto* sm = mesh.submeshes[i];
		result += std::to_string(sm->Lod) + ":";
		for (int j = 0; j < sm->NumPrimitives; j++)
		{
			auto* prim = sm->primitives_[j];
			result += std::to_string(prim->NumVertices) + "/" + std::to_string(3 * prim->NumTriangles) + ",";
			if (prim->NumVertices > 0 && prim->Vertices)
			{
				if (!first)
					first = &prim->Vertices[0].position;
				last = &prim->Vertices[prim->NumVertices - 1].position;
			}
		}
		result += ';';
	}
	if (first)
		for (auto* p : {first, last})
		{
			char text[160];
			snprintf(text, sizeof(text), "%.3f,%.3f,%.3f;", p->x, p->y, p->z);
			result += text;
		}
	return result;
}

struct MeshId
{
	int      index;
	uint32_t key;
};
struct Meshes
{
	std::unordered_map<LH3DMesh*, MeshId> ids;
	const void*                           pack = nullptr;
	int                                   count = 0;
	uint32_t                              nextKey = 1;
	void                                  Update()
	{
		auto* src = LH3DMesh::g_pack;
		if (src == pack && (!src || count == src->MeshCount))
			return;
		ids.clear();
		pack = src;
		count = src ? src->MeshCount : 0;
		for (int i = 0; i < count; i++)
			if (auto* mesh = src->Meshes[i])
				ids[mesh] = {i, nextKey++};
	}
	MeshId Get(Packet& p, LH3DMesh* mesh)
	{
		auto [it, added] = ids.try_emplace(mesh, MeshId{-1, nextKey});
		if (added)
		{
			auto        name = Signature(*mesh);
			wire::Alias a{nextKey++, static_cast<uint32_t>(name.size())};
			Append(p.aliases, &a, sizeof(a));
			Append(p.aliases, name.data(), name.size());
			++p.header.alias_count;
		}
		return it->second;
	}
};
// Sample only the first submesh, whose bind hierarchy the renderer uses.
// Reading a cached-out animation via GetListPtrFrames would reload it and
// mutate the game's cache, so use only already resident frames.
bool Animated(LH3DAnimatedObject& obj, LH3DSubMesh& sm, LHMatrix* out)
{
	auto* a = obj.CurrentAnim;
	if (!a || !a->ListPtrFrames || a->Duration <= 0 || a->NumFrames <= 0 || a->SubMeshCount <= 0 || !sm.Bones)
		return false;
	long t = obj.CurrentCycleTime, n = a->NumFrames;
	auto duration = long(a->Duration);
	if (!a->IsCyclic() && n > 1)
		duration = duration * n / (n - 1);
	if (t < 0 || t >= duration)
		t = 0;
	int   i = t * n / duration;
	int   j = i + 1 < n ? i + 1 : (a->IsCyclic() ? 0 : i);
	auto* from = a->ListPtrFrames[i]->SubMeshes[0];
	auto* to = a->ListPtrFrames[j]->SubMeshes[0];
	if (!from || !to || !from->Matrices || !to->Matrices || from->NumMatrices < sm.NumBones ||
	    to->NumMatrices < sm.NumBones)
		return false;
	float f = t * (float(n) / duration) - i;
	for (int k = 0; k < sm.NumBones; k++)
	{
		int parent = sm.Bones[k].Parent;
		if (parent >= k)
			return false;
		out[k].SetBlend(from->Matrices[k], to->Matrices[k], f);
		out[k].PostMultiply(parent < 0 ? obj.matrix : out[parent]);
	}
	return true;
}

void Pose(Packet& p, uint32_t id, MeshId key, LH3DMesh& mesh, LH3DObject& object)
{
	if (mesh.SubmeshCount < 1)
		return;
	auto& sm = *mesh.submeshes[0];
	int   n = sm.NumBones;
	if (n <= 0 || n > 256 || p.header.pose_count >= 4096)
		return;
	LHMatrix  sampled[256];
	LHMatrix* matrices = nullptr;
	if (object.IsComplex())
		matrices = static_cast<LH3DComplexObject&>(object).BoneMatrices;
	else if (object.IsAnimated() && Animated(static_cast<LH3DAnimatedObject&>(object), sm, sampled))
		matrices = sampled;
	if (!matrices)
		return;
	wire::Bones bones{id, key.index, key.key, static_cast<uint32_t>(n)};
	Append(p.poses, &bones, sizeof(bones));
	Append(p.poses, matrices, n * sizeof(LHMatrix));
	++p.header.pose_count;
}
// Zero is reserved for the player's hand. Other game objects have a serial
// number that survives a save/load, including serial zero on a new land.
uint32_t Id(const Object& obj)
{
	return obj.ObjectCreationIndex + 1;
}

void Emit(Packet& p, Meshes& meshes, LH3DObject& graphics, wire::Entity e)
{
	auto* mesh = graphics.GetMesh();
	if (!mesh)
		return;
	auto key = meshes.Get(p, mesh);
	e.mesh = key.index;
	e.mesh_key = key.key;
	if (graphics.IsMorphWithLand())
		e.flags |= 1;
	p.entities.push_back(e);
	Pose(p, e.id, key, *mesh, graphics);
}

void Draw(Packet& p, Meshes& meshes, Object& obj)
{
	LH3DObject* graphics = obj.Game3dObject;
	if (!graphics || graphics->GetDontDraw())
		return;
	wire::Entity e{};
	e.serial = obj.ObjectCreationIndex;
	e.id = Id(obj);
	e.object_type = obj.info ? obj.info->type : UINT32_MAX;
	memcpy(e.matrix, graphics->matrix.m, sizeof(e.matrix));
	e.cut = 1;
	// A building site is clipped at the built fraction of the full mesh.
	if (obj.IsFixed())
	{
		if (auto* building = dynamic_cast<MultiMapFixed*>(&obj); building && building->building_site)
			e.cut = std::clamp(building->PercentBuilt, 0.f, 1.f);
	}
	// These draw methods temporarily change the model before restoring it.
	if (obj.IsField())
	{
		auto& f = static_cast<Field&>(obj);
		if (!f.type_info || f.Ripeness < f.type_info->SproutedRipeness * .25f ||
		    f.FoodAmount < GPotInfo::GetInfo()[POT_INFO_HAND_FOOD].StartMultiPickupAmount)
			return;
		e.sink = std::clamp(f.GrowthZoomer.CurrentValue, -.8f, 0.f);
	}
	if (obj.IsTownDesireFlag())
	{
		auto& flag = static_cast<TownDesireFlags&>(obj);
		if (!flag.ParentTown.Get() || !flag.IsShowing())
			return;
		float start = flag.GetDesireInfo()->ShowsAfterPercent;
		float full = (1 - start) * .2f;
		if (flag.HeightZoomer.CurrentValue < full && full > start)
		{
			float ratio = (flag.HeightZoomer.CurrentValue - start) / (full - start);
			for (int i = 0; i < 9; i++)
				e.matrix[i] *= ratio;
		}
	}
	Emit(p, meshes, *graphics, e);
}

bool Listed(Packet& p, const Object& obj)
{
	return std::any_of(p.entities.begin(), p.entities.end(), [&](const auto& e) { return e.id == Id(obj); });
}

// The family, eyes and hand in the introduction are drawn separately from
// the landscape, even when the ordinary draw list is empty.
void Specials(Packet& p, Meshes& meshes, GGame& game)
{
	FOREACH_LH_LIST_HEAD(Whale, w, game.GameLists.whales)
	{
		if (!Listed(p, *w))
			Draw(p, meshes, *w);
	}
	if (auto* control = game.help_system ? game.help_system->DudeControl : nullptr)
	{
		for (int i = 0; i < HELPDUDE_LAST; i++)
		{
			auto* advisor = control->Dudes[i];
			if (!advisor || control->States[i] == HELPDUDE_CONTROL_STATE_HOME || !advisor->Object)
				continue;
			auto& g = *advisor->Object;
			if (auto* mesh = g.GetMesh())
				Pose(p, 0xc0000000u + i, meshes.Get(p, mesh), *mesh, g);
		}
	}
	if (Intro::FireBall && Intro::FireBall->State != CHEVEAUX_DE_FEU_STATE_GONE)
	{
		p.glows.resize(3);
		Point(p.glows.data(), Intro::FireBall->Pos);
	}
	auto part = [&](LH3DObject* g, uint32_t id, bool eye) {
		if (!g)
			return;
		wire::Entity e{};
		e.id = id;
		e.serial = id;
		e.cut = 1;
		e.object_type = UINT32_MAX;
		if (eye)
		{
			e.flags = 2;
			e.colour = g->color;
		}
		memcpy(e.matrix, g->matrix.m, sizeof(e.matrix));
		Emit(p, meshes, *g, e);
	};
	if (Intro::HandActivated)
		part(Intro::Hand, 0x80000000u, false);
	for (auto* v = SuperVillager::g_first; v; v = v->Next)
	{
		auto* obj = dynamic_cast<Object*>(static_cast<GameThingWithPos*>(v->UserData));
		if (!obj)
			continue;
		if (!Listed(p, *obj))
			part(v->Object, Id(*obj), false);
		if (v->Eyes)
			for (int i = 0; i < LH3D_EYE_PART_COUNT; i++)
				part(v->Eyes->Parts[i], 0x80000000u | (Id(*obj) << 3) | uint32_t(i + 1), true);
	}
}

void Hand(Packet& p, Meshes& meshes, GGame& game)
{
	if (game.PlayerIndex >= std::size(game.players) || game.MyNetworkPlayerID >= MAX_PLAYER_INTERFACES)
		return;
	auto* ui = game.MyInterface();
	auto* hand = ui ? ui->GetRenderHand() : nullptr;
	if (!hand || !hand->Get3DObject() || hand->SpriteCursor || SetupBox::Showing || !ui->IsActive() ||
	    (!hand->Inactive && (hand->CurrentState == HAND_STATES_INVISIBLE || hand->CursorOn)))
		return;
	auto& h = p.header;
	auto& g = *hand->Get3DObject();
	if (auto* mesh = g.GetMesh())
		Pose(p, 0, meshes.Get(p, mesh), *mesh, g);
	h.hand_state = hand->CurrentState;
	Point(h.hand_at, hand->GetPos());
	h.distance = hand->DistanceFromView;
	if (h.width && h.height)
	{
		h.mouse[0] = float(hand->ScreenPos.x) / h.width;
		h.mouse[1] = float(hand->ScreenPos.y) / h.height;
		h.flags |= 8;
	}
	if (auto* held = hand->HeldObject)
	{
		h.held = Id(*held);
		if (!Listed(p, *held))
			Draw(p, meshes, *held);
	}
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
			if (!(h.flags & 8))
				continue;
			q.x += h.mouse[0] * h.width;
			q.y += h.mouse[1] * h.height;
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
		for (auto* r = InfluenceCircle::g_first; r && p.rings.size() < 4; r = r->Next)
		{
			if (r->Player < 0 || r->Player >= 4 || !InfluenceCircle::g_b_valid[r->Player] || !(r->Radius > 0))
				continue;
			wire::Ring ring{};
			Point(ring.centre, r->Pos);
			ring.radius = r->Radius;
			ring.color = 0xff4646 | (uint32_t(height >= 200 ? 255 : (height - 100) * 1.2f) << 24);
			p.rings.push_back(ring);
		}
}

struct CameraLink
{
	uint64_t serial = 0, frame = 0;
	LHPoint  fromEye, fromFocus, wantedEye, wantedFocus;
	unsigned features = 0, hand = 0, buttons = 0, applied = 0;
	bool     drivable = false, updated = false;

	void Write(wire::Present& h)
	{
		if (!serial)
			return;
		if (updated)
			frame = h.frame;
		updated = false;
		h.flags |= 4;
		h.link_serial = serial;
		h.link_frame = frame;
		Point(h.from_eye, fromEye);
		Point(h.from_focus, fromFocus);
		Point(h.wanted_eye, wantedEye);
		Point(h.wanted_focus, wantedFocus);
		h.drivable = drivable;
		h.applied = applied;
		h.features = features;
		h.hand = hand;
		h.buttons = buttons;
	}
} linkState;
} // namespace
void Camera(GCamera& camera, LHPoint& origin, LHPoint& focus)
{
	if (!Active() || !(Request().flags & 8))
		return;
	auto& link = linkState;
	++link.serial;
	link.updated = true;
	link.fromEye = LH3DTech::g_camera.pos;
	link.fromFocus = LH3DTech::g_camera.foc;
	link.wantedEye = origin;
	link.wantedFocus = focus;
	link.features = CameraHelp::EnabledFeatures;
	link.hand = link.buttons = link.applied = 0;
	link.drivable = false;
	auto* mode = dynamic_cast<CameraModeNew3*>(camera.GetCurrentMode());
	if (!mode)
		return;
	link.hand = mode->HandStatus;
	link.buttons = mode->MouseButtons;
	link.drivable = !mode->HasFight && !mode->field_0x100 && !mode->field_0x101 && !mode->InputDisabled;
	const auto& step = Request();
	if (!link.drivable || !(step.flags & 4))
		return;
	for (int i = 0; i < 3; i++)
		if (!std::isfinite(step.eye[i]) || !std::isfinite(step.focus[i]))
			return;
	LHPoint eye(step.eye[0], step.eye[1], step.eye[2]);
	LHPoint target(step.focus[0], step.focus[1], step.focus[2]);
	if (eye == target)
		return;
	origin = eye;
	focus = target;
	camera.CameraOriginZoomer.SetPosition(origin);
	camera.CameraHeadingZoomer.SetPosition(focus);
	link.applied = step.sample;
}

void Snapshot(Packet& p, const wire::Step& request)
{
	static Meshes meshes;
	meshes.Update();
	auto* game = GGame::g_game;
	if (!game || !LH3DMesh::g_pack || !GLandscape::Filename[0])
	{
		linkState.serial = 0;
		return;
	}
	auto& h = p.header;
	h.flags |= 2;
	if (request.flags & 8)
		linkState.Write(h);
	else
		linkState.serial = 0;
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
	for (int i = 0; i < GLandscape::DrawObjectCount; i++)
		if (GLandscape::DrawObjectActive[i] && GLandscape::DrawObjects[i])
			Draw(p, meshes, *GLandscape::DrawObjects[i]);
	Specials(p, meshes, *game);
	Hand(p, meshes, *game);
	Hud(p, *game);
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
