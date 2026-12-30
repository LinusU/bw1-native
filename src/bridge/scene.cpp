// The objects of the land as the game has them when it presents a frame.
//
// The game draws only what is in view. Here is everything on the land, because Unreal also shows
// shadows and reflections of what is not. Most of it never changes, so each object remembers what was
// last sent for it.
#include "scene.h"
#include "bridge.h"
#include "extra.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>

#include "Black/Animal.h"
#include "Black/AnimalDove.h"
#include "Black/AnimatedStatic.h"
#include "Black/AnimatedStaticInfo.h"
#include "Black/Arena.h"
#include "Black/CarriedObject.h"
#include "Black/CitadelHeart.h"
#include "Black/CitadelPart.h"
#include "Black/ControlHand.h"
#include "Black/Creature.h"
#include "Black/Creature3D.h"
#include "Black/CreaturePhysical.h"
#include "Black/Creed.h"
#include "Black/Dolphin.h"
#include "Black/Field.h"
#include "Black/FieldTypeInfo.h"
#include "Black/FireEffect.h"
#include "Black/FireFly.h"
#include "Black/FishFarm.h"
#include "Black/Fragment.h"
#include "Black/Game.h"
#include "Black/Game3DObject.h"
#include "Black/HelpDudeControl.h"
#include "Black/HelpSystem.h"
#include "Black/Interface.h"
#include "Black/Intro.h"
#include "Black/JCGameBlock.h"
#include "Black/Landscape.h"
#include "Black/MagicFireBall.h"
#include "Black/MagicTeleport.h"
#include "Black/MapShield.h"
#include "Black/MultiMapFixed.h"
#include "Black/Object.h"
#include "Black/ObjectInfo.h"
#include "Black/OneOffSpellSeed.h"
#include "Black/PhysicsObject.h"
#include "Black/PileFood.h"
#include "Black/PileWood.h"
#include "Black/PotInfo.h"
#include "Black/PBall.h"
#include "Black/Reward.h"
#include "Black/Script.h"
#include "Black/ScriptHighlight.h"
#include "Black/SpellIcon.h"
#include "Black/SpellSeed.h"
#include "Black/TotemStatue.h"
#include "Black/Artifact.h"
#include "Black/TownCentre.h"
#include "Black/TownDesireFlags.h"
#include "Black/TownDesireInfo.h"
#include "Black/TownSpellIcon.h"
#include "Black/Villager.h"
#include "Black/VillagerStateTableInfo.h"
#include "Black/Whale.h"
#include "Black/Windmill.h"
#include "Black/WorshipSite.h"
#include "Black/WorshipTotem.h"
#include "Black/alexmfc.h"
#include "Lionhead/LH3DLib/development/CheveauxDeFeu.h"
#include "Lionhead/LH3DLib/development/ExtraBone.h"
#include "Lionhead/LH3DLib/development/FallingRoot.h"
#include "Lionhead/LH3DLib/development/LH3DAnim.h"
#include "Lionhead/LH3DLib/development/LH3DAnimatedObject.h"
#include "Lionhead/LH3DLib/development/LH3DCitadel.h"
#include "Lionhead/LH3DLib/development/LH3DComplexObject.h"
#include "Lionhead/LH3DLib/development/LH3DEye.h"
#include "Lionhead/LH3DLib/development/LH3DIsland.h"
#include "Lionhead/LH3DLib/development/LH3DJustFootPrint.h"
#include "Lionhead/LH3DLib/development/LH3DMath.h"
#include "Lionhead/LH3DLib/development/LH3DMesh.h"
#include "Lionhead/LH3DLib/development/LH3DMeshFootprint.h"
#include "Lionhead/LH3DLib/development/LH3DPrimitive.h"
#include "Lionhead/LH3DLib/development/LH3DSubMesh.h"
#include "Lionhead/LH3DLib/development/LH3DTech.h"
#include "Lionhead/LH3DLib/development/LH3DTexture.h"
#include "Lionhead/LH3DLib/development/SuperVillager.h"

namespace bw1::bridge
{
namespace
{
// Ids from here on are of things that are no objects of the game.
constexpr uint32_t kPart = 0x80000000u;
constexpr uint32_t kExtraId = 0xa0000000u;
// The parts of an object: 1 to 6 are a villager's eyes in a cutscene, 1 and 2 a creature's eyes, 3
// and 4 its eyelids, 1 to 3 the stones or lights of a gate.
constexpr uint32_t kAttached = 7;
// People and animals that the game does not draw are only posed when their shadows can matter.
constexpr float kPoseRange = 200;
constexpr int   kMaxBones = 256;
constexpr int   kHandBone = 15; // LH3D_OBJECT_HAND_BONE

uint32_t Id(const Object& object)
{
	return object.ObjectCreationIndex + 1;
}

uint32_t PartId(uint32_t owner, uint32_t part)
{
	return kPart | owner << 3 | part;
}

void Append(std::vector<uint8_t>& out, const void* bytes, size_t size)
{
	auto* b = static_cast<const uint8_t*>(bytes);
	out.insert(out.end(), b, b + size);
}

// The renderer finds loose .l3d files with bw1_formats::Mesh::signature.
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
	// Some are nothing but a footprint.
	auto* prints = reinterpret_cast<LH3DMeshFootprintData*>(mesh.GetFootprintData());
	if (result.empty() && mesh.IsContainsLandscapeFeature() && prints && prints->Count)
	{
		auto&    print = *prints->First;
		uint32_t sum = 0;
		for (int i = 0; i < print.Width * print.Height; i++)
			for (int shift = 0; shift < 16; shift += 4)
				sum += print.Pixels[i] >> shift & 15;
		result = "print:" + std::to_string(print.Width) + "/" + std::to_string(print.Height) + ":" + std::to_string(sum) + ";";
	}
	return result;
}

struct Meshes
{
	struct Entry
	{
		int         index;
		uint32_t    key;
		int         count;
		const void* submeshes;
	};
	std::unordered_map<const LH3DMesh*, Entry> entries;
	const void*                                pack = nullptr;
	int                                        count = 0;
	uint32_t                                   nextKey = 1;

	void Update()
	{
		auto* source = LH3DMesh::g_pack;
		if (source == pack && (!source || count == source->MeshCount))
			return;
		entries.clear();
		pack = source;
		count = source ? source->MeshCount : 0;
		for (int i = 0; i < count; i++)
			if (auto* mesh = source->Meshes[i])
				entries[mesh] = {i, nextKey++, mesh->SubmeshCount, mesh->submeshes};
	}

	// `name` is for those that the game mixes, which look like none of their files.
	Entry Get(Packet& p, LH3DMesh& mesh, const char* name = nullptr)
	{
		auto [it, added] = entries.try_emplace(&mesh);
		auto& entry = it->second;
		// Another mesh can come to the place of one that the game has released.
		if (added || entry.count != mesh.SubmeshCount || entry.submeshes != mesh.submeshes)
		{
			entry = {-1, nextKey++, mesh.SubmeshCount, mesh.submeshes};
			auto        text = name ? name : Signature(mesh);
			wire::Alias alias{entry.key, static_cast<uint32_t>(text.size())};
			Append(p.aliases, &alias, sizeof(alias));
			Append(p.aliases, text.data(), text.size());
			++p.header.alias_count;
		}
		return entry;
	}
};

// The creatures and the hand, which the game mixes out of several files.
struct Shapes
{
	struct Sent
	{
		float                              amounts[3];
		std::vector<std::vector<uint16_t>> skins;
	};
	std::unordered_map<uint32_t, Sent> sent;

	// Sends what is new about it: the amounts always, and the skins that have changed.
	void Update(Packet& p, Meshes& meshes, const Morphable& m)
	{
		auto* mesh = m.meshes[MORPHABLE_MESH_MORPHED];
		if (!mesh || m.CurrentMesh != MORPHABLE_MESH_MORPHED)
			return;
		std::string name = std::string("CreatureMesh_") + m.names[MORPHABLE_MESH_BASE].string;
		for (auto& c : name)
			if (!isalnum(static_cast<unsigned char>(c)))
				c = '_';
		uint32_t key = meshes.Get(p, *mesh, name.c_str()).key;
		if (!(p.asked & wire::kStepShapes))
			return;
		float amounts[] = {m.MorphedEvilGood, m.MorphedThinFat, m.MorphedWeakStrong};
		auto [it, added] = sent.try_emplace(key);
		auto& last = it->second;
		last.skins.resize(mesh->SkinCount);
		auto        at = p.shapes.size();
		wire::Shape shape{key, amounts[0], amounts[1], amounts[2], 0};
		Append(p.shapes, &shape, sizeof(shape));
		for (int i = 0; i < mesh->SkinCount; i++)
		{
			auto* texture = mesh->skins[i];
			auto* memory = texture ? texture->GetSRamTex() : nullptr;
			auto* pixels = memory ? memory->GetSoftSurface() : nullptr;
			if (!pixels)
				continue;
			uint32_t width = memory->Format.GetWidth(), height = memory->Format.GetHeight();
			size_t   count = size_t(width) * height;
			auto&    skin = last.skins[i];
			if (skin.size() == count && !memcmp(skin.data(), pixels, count * sizeof(*pixels)))
				continue;
			skin.assign(pixels, pixels + count);
			Append(p.shapes, texture->id, width, height, skin, memory->Format.Type == LH3D_TEXTURE_FORMAT_555);
			shape.skin_count++;
		}
		if (!added && !shape.skin_count && !memcmp(amounts, last.amounts, sizeof(amounts)))
			return p.shapes.resize(at);
		memcpy(last.amounts, amounts, sizeof(amounts));
		memcpy(p.shapes.data() + at, &shape, sizeof(shape));
		p.shape_count++;
	}

private:
	static void Append(std::vector<uint8_t>& out, const void* bytes, size_t size)
	{
		bridge::Append(out, bytes, size);
	}

	static void Append(std::vector<uint8_t>& out, uint32_t id, uint32_t width, uint32_t height,
	                   const std::vector<uint16_t>& pixels, bool opaque)
	{
		wire::Skin head{id, width, height};
		Append(out, &head, sizeof(head));
		auto at = out.size();
		out.resize(at + pixels.size() * 4);
		auto* to = out.data() + at;
		int   green = LH3DTexture::g_b_use_565 ? 6 : 5;
		auto  part = [&to](uint32_t value, int bits) { *to++ = (value & ((1 << bits) - 1)) * 255 / ((1 << bits) - 1); };
		for (uint32_t c : pixels)
			if (opaque)
				part(c >> (5 + green), 5), part(c >> 5, green), part(c, 5), part(1, 1);
			else
				part(c >> 8, 4), part(c >> 4, 4), part(c, 4), part(c >> 12, 4);
	}
};

// One frame of an animation before the bones are joined, as LH3DAnim::SetTransform and
// CombineTransform have it. GetListPtrFrames would load an animation that the game has put out of its
// cache, so this only takes what is there.
bool Sample(const LH3DAnim* a, long time, bool combine, int count, LHMatrix* out)
{
	if (!a || !a->ListPtrFrames || a->NumFrames <= 0 || a->SubMeshCount <= 0)
		return false;
	long frames = a->NumFrames;
	bool cyclic = a->Flags & LH3D_ANIM_FLAG_CYCLIC;
	long duration = cyclic || frames == 1 ? a->Duration : a->Duration * frames / (frames - 1);
	if (duration <= 0)
		return false;
	long frame = frames * time / duration;
	if (frame >= frames || frame < 0)
		frame = time = 0;
	long next = frame + 1;
	if (next == frames)
		next = cyclic || combine ? 0 : frames - 1;
	auto* from = a->ListPtrFrames[frame]->SubMeshes[0];
	auto* to = a->ListPtrFrames[next]->SubMeshes[0];
	if (!from || !to || !from->Matrices || !to->Matrices || from->NumMatrices < count || to->NumMatrices < count)
		return false;
	float blend = time * ((float)frames / duration) - frame;
	for (int i = 0; i < count; i++)
		out[i].SetBlend(from->Matrices[i], to->Matrices[i], blend);
	return true;
}

struct Skeleton
{
	int      count = 0;
	LHMatrix bones[kMaxBones];

	// Every bone in the world. `last` is what the animation changes from, by the fraction `blend`.
	bool Pose(LH3DMesh& mesh, const LHMatrix& root, const LH3DAnim* anim, long time, const LH3DAnim* last = nullptr,
	          long lastTime = 0, float blend = 0)
	{
		count = 0;
		if (mesh.SubmeshCount < 1)
			return false;
		auto& sm = *mesh.submeshes[0];
		int   n = sm.NumBones;
		if (n <= 0 || n > kMaxBones || !sm.Bones || !Sample(anim, time, last, n, bones))
			return false;
		if (last)
		{
			LHMatrix other[kMaxBones];
			if (!Sample(last, lastTime, true, n, other))
				return false;
			for (int i = 0; i < n; i++)
				for (int j = 0; j < 12; j++)
					bones[i].m[j] = bones[i].m[j] * (1 - blend) + other[i].m[j] * blend;
		}
		for (int i = 0; i < n; i++)
		{
			int parent = sm.Bones[i].Parent;
			if (parent >= i)
				return false;
			bones[i].PostMultiply(parent < 0 ? root : bones[parent]);
		}
		count = n;
		return true;
	}

	// As LH3DAnimatedObject::Draw does it.
	bool Pose(const LH3DAnimatedObject& g, LH3DMesh& mesh, const LHMatrix& root, long time)
	{
		if (g.BlendFactor == 0)
			return Pose(mesh, root, g.CurrentAnim, time);
		return Pose(mesh, root, g.CurrentAnim, time, g.LastAnim, g.LastCycleTime, g.BlendFactor);
	}
};

// How an object is drawn, where that is not just its Game3dObject.
enum class Kind : uint8_t
{
	Plain,
	Hidden,
	Building,
	Shrine,
	Totem,
	Field,
	Flag,
	Pot,
	Pile,
	Villager,
	Animal,
	Dove,
	Living,
	Creature,
	Windmill,
	Town,
	Highlight,
	Statue,
	Gate,
	Temple,
	Ball,
	Seed,
};

Kind Classify(Object& object)
{
	// Their Draw() is empty, or draws no mesh of the game's.
	if (dynamic_cast<FishFarm*>(&object) || dynamic_cast<Dolphin*>(&object) || dynamic_cast<MapShield*>(&object) ||
	    dynamic_cast<MagicFireBall*>(&object) || dynamic_cast<ArenaSpellIcon*>(&object) ||
	    dynamic_cast<Creed*>(&object) || dynamic_cast<Fragment*>(&object) || dynamic_cast<FireFly*>(&object) ||
	    dynamic_cast<MagicTeleport*>(&object) || dynamic_cast<TownArtifact*>(&object) ||
	    dynamic_cast<GArena*>(&object))
		return Kind::Hidden;
	if (dynamic_cast<OneOffSpellSeed*>(&object))
		return Kind::Seed;
	if (dynamic_cast<SpellSeed*>(&object))
		return Kind::Hidden;
	if (dynamic_cast<ScriptHighlight*>(&object))
		return Kind::Highlight;
	if (dynamic_cast<TotemStatue*>(&object))
		return Kind::Statue;
	if (dynamic_cast<AnimatedStatic*>(&object))
		return Kind::Gate;
	if (dynamic_cast<CitadelHeart*>(&object))
		return Kind::Temple;
	if (dynamic_cast<PBall*>(&object))
		return Kind::Ball;
	if (dynamic_cast<Creature*>(&object))
		return Kind::Creature;
	if (dynamic_cast<Villager*>(&object))
		return Kind::Villager;
	if (dynamic_cast<Dove*>(&object))
		return Kind::Dove;
	if (dynamic_cast<Animal*>(&object))
		return Kind::Animal;
	if (dynamic_cast<Living*>(&object))
		return Kind::Living;
	if (dynamic_cast<PileFood*>(&object) || dynamic_cast<PileWood*>(&object))
		return Kind::Pile;
	if (dynamic_cast<Pot*>(&object))
		return Kind::Pot;
	if (object.IsField())
		return Kind::Field;
	if (object.IsTownDesireFlag())
		return Kind::Flag;
	if (dynamic_cast<Windmill*>(&object))
		return Kind::Windmill;
	if (dynamic_cast<TownCentre*>(&object))
		return Kind::Town;
	if (dynamic_cast<WorshipTotem*>(&object))
		return Kind::Totem;
	if (dynamic_cast<WorshipSite*>(&object) || dynamic_cast<SpellIcon*>(&object))
		return Kind::Shrine;
	if (dynamic_cast<MultiMapFixed*>(&object))
		return Kind::Building;
	return Kind::Plain;
}

enum class How
{
	Drawn,   // By the game, in this frame.
	Undrawn, // On the land, out of view.
	Loose,   // Placed by whatever holds or throws it.
};

// What Living::PreDrawScale and PreDrawShear do for one that is drawn.
LHMatrix Placed(Living& living, bool moving, bool shear)
{
	auto&    game = *GGame::g_game;
	LHPoint  at;
	LHMatrix m;
	GLandscape::ConvertMapCoordToLandscapePoint(living.Pos, at);
	if (moving)
	{
		LHPoint from;
		GLandscape::ConvertMapCoordToLandscapePoint(living.coords, from);
		at = from * (1 - game.TurnFraction) + at * game.TurnFraction;
	}
	m.SetScale(living.GetScale());
	m.PostTranslation(at);
	m.RotateY(living.GetYAngle() + HALF_PI_F);
	if (shear && living.Pos.Altitude() <= 0.2f)
	{
		constexpr float kMost = 0.3f;
		LHMatrix        lean;
		lean.SetIdentity();
		lean._12 = std::clamp(LH3DIsland::GetAltitude(m * LHPoint(1, 0, 0)) - at.y, -kMost, kMost);
		lean._32 = std::clamp(LH3DIsland::GetAltitude(m * LHPoint(0, 0, 1)) - at.y, -kMost, kMost);
		m.PreMultiply(lean);
	}
	return m;
}

// Something that Extra() was told of.
struct ExtraThing
{
	uint32_t              id, owner, flags, colour;
	const LH3DObject*     object;
	LH3DMesh*             mesh;
	LHMatrix              matrix;
	std::vector<LHMatrix> bones; // As they were then: the game uses one sailor for the whole crew.
	const char*           name;  // Of its mesh, for one that its signature does not tell from another.
};

std::vector<ExtraThing> extras;
// Those without an owner keep their id by the object and how often it was drawn in the frame.
std::map<std::pair<const LH3DObject*, int>, uint32_t> extraIds;

class Store
{
public:
	Packet* p = nullptr;
	Meshes  meshes;
	Shapes  shapes;

	void Begin(Packet& packet)
	{
		p = &packet;
		meshes.Update();
		++frame;
		visited = 0;
	}

	void Clear()
	{
		dense.clear();
		sparse.clear();
		ids.clear();
		seen.clear();
		entries.clear();
		unused.clear();
		shapes.sent.clear();
	}

	// Everything that was not visited since Begin() is gone.
	void End()
	{
		if (visited == ids.size() - unused.size())
			return;
		for (uint32_t i = 0; i < ids.size(); i++)
			if (ids[i] && seen[i] != frame)
			{
				Hide(i);
				Index(ids[i]) = 0;
				ids[i] = 0;
				entries[i] = {};
				unused.push_back(i);
			}
	}

	void Bones(uint32_t id, const Meshes::Entry& mesh, uint32_t flags, const LHMatrix* matrices, int count)
	{
		wire::Bones head{id, mesh.index, mesh.key, flags, static_cast<uint32_t>(count)};
		Append(p->bones, &head, sizeof(head));
		Append(p->bones, matrices, count * sizeof(LHMatrix));
		++p->header.bones_count;
	}

	// The bones that belong to the vertices of a complex object, which are in the world already.
	void Complex(uint32_t id, uint32_t flags, LH3DObject& g)
	{
		auto* mesh = g.GetMesh();
		if (!mesh || mesh->SubmeshCount < 1 || mesh->submeshes[0]->NumBones > kMaxBones)
			return;
		int count = mesh->submeshes[0]->NumBones;
		if (g.IsComplex())
		{
			if (auto* bones = static_cast<LH3DComplexObject&>(g).BoneMatrices)
				Bones(id, meshes.Get(*p, *mesh), flags, bones, count);
		}
		else if (g.IsAnimated())
		{
			auto& animated = static_cast<LH3DAnimatedObject&>(g);
			if (skeleton.Pose(animated, *mesh, g.matrix, animated.CurrentCycleTime))
				Bones(id, meshes.Get(*p, *mesh), flags, skeleton.bones, count);
		}
	}

	void Part(uint32_t id, uint32_t owner, LH3DObject* g, const LHMatrix& matrix, const uint32_t* colour = nullptr)
	{
		auto* mesh = g ? g->GetMesh() : nullptr;
		if (!mesh)
			return;
		uint32_t slot;
		if (!Visit(id, slot))
			return;
		wire::Entity e = Blank(id);
		e.owner = owner;
		memcpy(e.matrix, matrix.m, sizeof(e.matrix));
		if (colour)
		{
			e.flags |= wire::kEntityColour;
			e.colour = *colour;
		}
		Show(slot, *mesh, e);
	}

	// A person in a cutscene, who SuperVillager::Draw turns smoothly and LH3DEye::Draw gives eyes.
	// Everything here comes from the state they leave behind, so that the eyes are where the head is.
	void Actor(SuperVillager& v)
	{
		auto* object = dynamic_cast<Object*>(static_cast<GameThingWithPos*>(v.UserData));
		auto* mesh = v.Object ? v.Object->Meshes[0] : nullptr;
		if (!object || !mesh)
			return;
		auto     id = Id(*object);
		uint32_t slot;
		if (!Visit(id, slot))
			return;
		entries[slot].object = nullptr;
		auto&    g = *v.Object;
		LHMatrix root = g.matrix;
		bool     blend = g.BlendTime != 0 && !v.NoSmoothing;
		bool     swims = !blend && g.CurrentAnim && !strcmp(g.CurrentAnim->name, "M_P_Swim2");
		if (float heading = angle_correct(g.y_angle); v.Heading != heading && !v.NoSmoothing && !swims)
			root.RotateY(v.Heading - heading);
		bool posed = blend ? skeleton.Pose(*mesh, root, g.CurrentAnim, g.CurrentCycleTime, g.LastAnim,
		                                   g.LastCycleTime, g.BlendFactor)
		                   : skeleton.Pose(*mesh, root, g.CurrentAnim, g.CurrentCycleTime);
		wire::Entity e = Blank(id);
		e.object_type = object->info ? object->info->type : UINT32_MAX;
		memcpy(e.matrix, root.m, sizeof(e.matrix));
		if (posed)
			e.flags |= wire::kEntityPosed;
		Show(slot, *mesh, e);
		if (!posed)
			return;
		Bones(id, meshes.Get(*p, *mesh), 0, skeleton.bones, skeleton.count);
		if (!v.Eyes || !v.Eyes->Bones)
			return;
		auto&    eyes = *v.Eyes;
		LHMatrix turn;
		turn.SetIdentity();
		turn._11 = -1;
		turn.PostRotateY(PI_F);
		for (int side = 0; side < 2; side++)
		{
			int bone = eyes.Bones->BoneIndex[side];
			if (bone < 0 || bone >= skeleton.count)
				continue;
			LHMatrix eye = skeleton.bones[bone];
			eye.PreMultiply(eyes.Bones->Matrix[side]);
			eye.PreMultiply(turn);
			LHMatrix ball = eye, upper = eye, lower = eye;
			if (eyes.Angle != 0)
				ball.RotateY(eyes.Angle);
			upper.RotateX(eyes.LidClosure * 0.47f);
			lower.RotateX(eyes.LidClosure * -0.35f);
			auto     first = side * 3 + 1;
			auto**   lids = eyes.Parts + side * 2;
			uint32_t colour = lids[0] ? lids[0]->color : ~0u;
			Part(PartId(id, first), id, lids[0], upper, &colour);
			Part(PartId(id, first + 1), id, lids[1], lower, &colour);
			// One eyeball is drawn twice.
			Part(PartId(id, first + 2), id, eyes.Parts[4], ball, &colour);
		}
	}

	void Add(Object& object, How how)
	{
		auto     id = Id(object);
		uint32_t slot;
		if (!Visit(id, slot))
			return;
		if (entries[slot].object != &object)
		{
			entries[slot].object = &object;
			entries[slot].graphics = nullptr;
			entries[slot].kind = Classify(object);
		}
		auto kind = entries[slot].kind;
		if (kind == Kind::Hidden || (object.GameThing::Flags & GAME_THING_FLAG_UNAVAILABLE))
			return Hide(slot);
		LH3DObject* g = object.Game3dObject;
		// Its drawing keeps this up to date for the rest of the game, which has not come to it yet.
		if (kind == Kind::Creature)
		{
			auto* physical = static_cast<Creature&>(object).physical;
			g = physical && physical->Creature3d ? physical->Creature3d->Get3DObject() : nullptr;
		}
		auto* mesh = g && !g->GetDontDraw() ? g->GetMesh() : nullptr;
		if (!mesh)
			return Hide(slot);
		if (kind == Kind::Creature)
			shapes.Update(*p, meshes, *static_cast<Creature&>(object).physical->Creature3d);
		auto& entry = entries[slot];
		if (entry.graphics != g)
		{
			entry.graphics = g;
			entry.moving = g->IsComplex() || g->IsAnimated();
			entry.mesh = nullptr;
		}

		float    sink = 0, cut = 1, scale = 1, rise = 0;
		uint32_t tint = 0, crop = 0;
		switch (kind)
		{
		case Kind::Building:
		case Kind::Windmill:
		case Kind::Town:
		case Kind::Gate:
		case Kind::Shrine:
		case Kind::Totem: {
			auto& building = static_cast<MultiMapFixed&>(object);
			bool  shrine = kind == Kind::Shrine || kind == Kind::Totem;
			if (shrine ? !building.IsBuilt() : building.IsDrawBuilding() == true)
				cut = kind == Kind::Totem ? 0 : std::clamp(building.GetPercentForDrawBuilding(), 0.f, 1.f);
			break;
		}
		case Kind::Field: {
			auto& field = static_cast<Field&>(object);
			if (!field.type_info || field.Ripeness < field.type_info->SproutedRipeness * .25f ||
			    field.FoodAmount < GPotInfo::GetInfo()[POT_INFO_HAND_FOOD].StartMultiPickupAmount)
				cut = 0;
			sink = std::clamp(field.GrowthZoomer.CurrentValue, -.8f, 0.f);
			tint = FieldTint(field);
			crop = wire::kEntityCrop;
			break;
		}
		case Kind::Flag: {
			auto& flag = static_cast<TownDesireFlags&>(object);
			if (!flag.ParentTown.Get() || !flag.IsShowing())
			{
				cut = 0;
				break;
			}
			float start = flag.GetDesireInfo()->ShowsAfterPercent;
			float full = (1 - start) * .2f;
			if (flag.HeightZoomer.CurrentValue < full && full > start)
				scale = (flag.HeightZoomer.CurrentValue - start) / (full - start);
			break;
		}
		case Kind::Highlight: {
			auto& highlight = static_cast<ScriptHighlight&>(object);
			if (highlight.Hidden || !(GGame::g_game->script->DrawHighlight || highlight.IsDidYouKnow()))
				cut = 0;
			break;
		}
		case Kind::Statue:
			if (!static_cast<TotemStatue&>(object).IsBuilt() || object.GetLife() <= 0)
				cut = 0;
			break;
		case Kind::Temple: {
			auto& temple = static_cast<CitadelHeart&>(object);
			// What LH3DCitadel::Draw goes by, which Citadel::Process keeps at the percent built.
			cut = std::clamp(reinterpret_cast<LH3DCitadel*>(temple.Game3dObject)->Life, 0.f, 1.f);
			// DestructionFlashEndTime
			if (temple.DestructionStarted && temple.DestructionTime > 21.8f)
				cut = 0;
			break;
		}
		case Kind::Ball:
			if (static_cast<PBall&>(object).State == PBALL_STATE_HIDDEN)
				cut = 0;
			break;
		case Kind::Seed:
			if (!static_cast<OneOffSpellSeed&>(object).Graphic.Get())
				cut = 0;
			break;
		case Kind::Pot:
			if (static_cast<Pot&>(object).ResourceAmount == 0)
				cut = 0;
			break;
		case Kind::Pile:
			if (how != How::Loose)
			{
				float altitude = static_cast<PileResource&>(object).AltitudeZoomer.GetCurrentValue();
				rise = altitude - object.Pos.Altitude();
				if (altitude <= -object.GetHeight())
					cut = 0;
			}
			break;
		case Kind::Villager:
			if (how != How::Loose)
			{
				auto& villager = static_cast<Villager&>(object);
				auto  state = villager.action.GetState(LIVING_ACTION_INDEX_TOP);
				if ((villager.Flags & VILLAGER_FLAG_AT_HOME) ||
				    GVillagerStateTableInfo::GetInfo()[state].Anim == ANM_DONT_DRAW)
					cut = 0;
			}
			break;
		default:
			break;
		}
		// A field is there also with nothing growing on it.
		if (cut <= 0 && !crop)
			return Hide(slot);

		if (!entry.moving)
		{
			// Nearly everything stops here, nearly always.
			if (!entry.shown || entry.mesh != mesh || entry.sent.cut != cut || entry.sent.sink != sink ||
			    entry.sent.colour != tint || entry.scale != scale || entry.rise != rise || memcmp(entry.matrix.m, g->matrix.m, sizeof(LHMatrix)))
			{
				entry.mesh = mesh;
				entry.matrix = g->matrix;
				entry.scale = scale;
				entry.rise = rise;
				wire::Entity e = Blank(id);
				e.object_type = object.info ? object.info->type : UINT32_MAX;
				if (g->IsMorphWithLand())
					e.flags |= wire::kEntityMorph;
				if (how != How::Loose)
					e.flags |= OnLand(*g);
				memcpy(e.matrix, g->matrix.m, sizeof(e.matrix));
				for (int i = 0; i < 9; i++)
					e.matrix[i] *= scale;
				e.matrix[10] += rise;
				e.cut = cut;
				e.sink = sink;
				e.flags |= crop;
				e.colour = tint;
				Show(slot, *mesh, e);
			}
		}
		else
			Move(slot, object, *g, *mesh, how, cut);

		if (kind == Kind::Windmill)
		{
			LHPoint at;
			if (Windmill::Sails && object.Game3dObject->GetSpecialPos(0, at))
			{
				LHMatrix m;
				m.SetScale(object.GetScale());
				m.PostTranslation(at);
				m.RotateY(object.GetYAngle());
				m.RotateZ(Windmill::SailsAngle);
				Part(PartId(id, kAttached), id, Windmill::Sails, m);
			}
		}
		else if (kind == Kind::Statue)
		{
			if (auto* base = static_cast<TotemStatue&>(object).Game3dObject)
				Part(PartId(id, kAttached), id, base, base->matrix);
		}
		else if (kind == Kind::Gate)
			GateStones(id, static_cast<AnimatedStatic&>(object), *g, *mesh);
		else if (kind == Kind::Town && object.GetLife() > 0)
		{
			for (auto* icon : static_cast<TownCentre&>(object).icons)
				if (icon)
					Add(*icon, how);
		}
		else if (kind == Kind::Creature)
		{
			auto* held = static_cast<Creature&>(object).physical->Creature3d->HeldObject;
			if (held && !held->IsCreature())
				Add(*held, How::Loose);
		}
	}

	// The colour that Field::Draw gives the crop: green while it grows, white for the
	// picture's own gold when it is ripe, and charred by a fire.
	static uint32_t FieldTint(Field& field)
	{
		auto mix = [](uint32_t from, uint32_t to, float amount) {
			auto     a = static_cast<uint32_t>(std::clamp(amount, 0.f, 1.f) * 255.f);
			uint32_t out = 0xff000000;
			for (int shift = 0; shift < 24; shift += 8)
				out |= (((from >> shift & 255) * (255 - a) + (to >> shift & 255) * a) / 255) << shift;
			return out;
		};
		constexpr uint32_t growing = 0x799119, lime = 0xaad443, ripe = 0xffffff;
		auto*              info = field.type_info;
		uint32_t           colour = 0xff000000 | ripe;
		if (info && field.Ripeness < info->SproutedRipeness)
			colour = mix(growing, lime, 1 - field.FoodAmount / info->MaxFood);
		else if (info && field.Ripeness < info->RipeRipeness)
			colour = mix(growing, ripe,
			             (field.Ripeness - info->SproutedRipeness) / (info->RipeRipeness - info->SproutedRipeness));
		if (FireEffect* fire = field.GetFireEffect())
		{
			uint32_t charred = fire->GetFireEffectCharingColor(), out = 0xff000000;
			for (int shift = 0; shift < 24; shift += 8)
				out |= ((colour >> shift & 255) * (charred >> shift & 255) / 255) << shift;
			colour = out;
		}
		return colour;
	}

	// The footprint of a mesh that is not there itself.
	void Leave(LH3DMesh& mesh, const LHMatrix& matrix, bool brook = false)
	{
		if (!mesh.IsContainsLandscapeFeature())
			return;
		auto             key = meshes.Get(*p, mesh);
		wire::Footprint& f = p->footprints.emplace_back();
		f.mesh = key.index;
		f.mesh_key = key.key;
		f.brook = brook;
		memcpy(f.matrix, matrix.m, sizeof(f.matrix));
	}

	// What Extra() was told of since the last frame.
	void Add(const ExtraThing& t)
	{
		uint32_t slot;
		if (!t.mesh || !Visit(t.id, slot))
			return;
		wire::Entity e = Blank(t.id);
		e.owner = t.owner;
		e.flags = t.flags;
		e.colour = t.colour;
		memcpy(e.matrix, t.matrix.m, sizeof(e.matrix));
		if (t.name)
			meshes.Get(*p, *t.mesh, t.name);
		Show(slot, *t.mesh, e);
		if (!t.bones.empty())
			Bones(t.id, meshes.Get(*p, *t.mesh), 0, t.bones.data(), t.bones.size());
	}

private:
	struct Entry
	{
		const Object*   object = nullptr;
		LH3DObject*     graphics = nullptr;
		LH3DMesh*       mesh = nullptr;
		LHMatrix        matrix;
		float           scale = 1, rise = 0;
		Kind            kind = Kind::Plain;
		bool            moving = false; // It has a skeleton.
		bool            shown = false;
		const LH3DAnim* anim = nullptr; // Which goes on out of the game's view,
		long            time = 0;       // up to here.
		wire::Entity    sent{};
	};

	uint32_t              frame = 0;
	size_t                visited = 0;
	std::vector<uint32_t> dense; // The slot + 1 of an id.
	std::unordered_map<uint32_t, uint32_t> sparse;
	std::vector<uint32_t> ids, seen; // Of each slot. The id is 0 when it is free.
	std::vector<Entry>    entries;
	std::vector<uint32_t> unused;
	Skeleton              skeleton;

	static wire::Entity Blank(uint32_t id)
	{
		wire::Entity e{};
		e.id = id;
		e.object_type = UINT32_MAX;
		e.cut = 1;
		return e;
	}

	// What LH3DLandscape::DrawShadowOnTexture goes by.
	static uint32_t OnLand(LH3DObject& g)
	{
		return g.IsShadowOnTexture() || g.IsFootPrintOnTexture() ? wire::kEntityOnLand : 0;
	}

	uint32_t& Index(uint32_t id)
	{
		if (id >= 1 << 20)
			return sparse[id];
		if (id >= dense.size())
			dense.resize(id + id / 2 + 1024);
		return dense[id];
	}

	// Whether this is the first time in this frame.
	bool Visit(uint32_t id, uint32_t& slot)
	{
		auto& index = Index(id);
		if (!index)
		{
			if (unused.empty())
			{
				unused.push_back(ids.size());
				ids.push_back(0);
				seen.push_back(0);
				entries.emplace_back();
			}
			slot = unused.back();
			unused.pop_back();
			ids[slot] = id;
			index = slot + 1;
		}
		slot = index - 1;
		if (seen[slot] == frame)
			return false;
		seen[slot] = frame;
		++visited;
		return true;
	}

	void Show(uint32_t slot, LH3DMesh& mesh, wire::Entity& e)
	{
		auto key = meshes.Get(*p, mesh);
		e.mesh = key.index;
		e.mesh_key = key.key;
		auto& entry = entries[slot];
		if (entry.shown && !memcmp(&e, &entry.sent, sizeof(e)))
			return;
		entry.shown = true;
		entry.sent = e;
		p->entities.push_back(e);
	}

	void Hide(uint32_t slot)
	{
		if (entries[slot].shown)
			p->removed.push_back(ids[slot]);
		entries[slot].shown = false;
	}

	// Things with a skeleton, which the game places as it draws them.
	void Move(uint32_t slot, Object& object, LH3DObject& g, LH3DMesh& mesh, How how, float cut)
	{
		auto&           entry = entries[slot];
		auto            kind = entry.kind;
		LHMatrix        root = g.matrix;
		const LHMatrix* bones = nullptr;
		int             count = mesh.SubmeshCount > 0 ? mesh.submeshes[0]->NumBones : 0;
		bool            posed = false;
		if (g.IsComplex())
		{
			bones = count <= kMaxBones ? static_cast<LH3DComplexObject&>(g).BoneMatrices : nullptr;
			posed = bones;
		}
		else
		{
			auto& animated = static_cast<LH3DAnimatedObject&>(g);
			auto* anim = animated.CurrentAnim;
			auto  time = animated.CurrentCycleTime;
			bool  tilts = kind == Kind::Animal || kind == Kind::Dove;
			bool  living = kind == Kind::Villager || tilts || kind == Kind::Living;
			if (living && how == How::Undrawn)
			{
				auto& body = static_cast<Living&>(object);
				bool  moves = anim && !(anim->Flags & LH3D_ANIM_FLAG_TIME_BASED) && body.IsMovingForAnimation();
				LHPoint at;
				GLandscape::ConvertMapCoordToLandscapePoint(object.Pos, at);
				if (at.GetDistanceSq(LH3DTech::g_camera.pos) > kPoseRange * kPoseRange)
				{
					entry.anim = nullptr;
					return;
				}
				root = Placed(body, moves, kind != Kind::Dove);
				if (anim && entry.anim == anim)
					time = entry.time + Elapsed(body, *anim, moves);
				if (anim && time >= anim->Duration)
					time = (anim->Flags & LH3D_ANIM_FLAG_CYCLIC) && anim->Duration > 0 ? time % anim->Duration
					                                                                   : anim->Duration;
			}
			entry.anim = anim;
			entry.time = time;
			if (tilts && how != How::Loose)
				if (float angle = static_cast<Animal&>(object).AngleZoomer.CurrentValue; angle != 0)
					root.RotateZ(angle);
			posed = anim;
			if (anim && skeleton.Pose(animated, mesh, root, time))
				bones = skeleton.bones;
			else if (how != How::Undrawn)
				posed = false;
		}
		wire::Entity e = Blank(ids[slot]);
		e.object_type = object.info ? object.info->type : UINT32_MAX;
		if (g.IsMorphWithLand())
			e.flags |= wire::kEntityMorph;
		if (posed)
			e.flags |= wire::kEntityPosed;
		if (how != How::Loose)
			e.flags |= OnLand(g);
		e.cut = cut;
		memcpy(e.matrix, root.m, sizeof(e.matrix));
		Show(slot, mesh, e);
		if (!bones)
			return;
		Bones(e.id, meshes.Get(*p, mesh), 0, bones, count);
		if (kind != Kind::Villager || how == How::Loose || count <= kHandBone)
			return;
		// What LH3DStaticObject::SetLinkedPosition does.
		auto  type = static_cast<CARRIED_OBJECT>(static_cast<Villager&>(object).CarriedObjectType);
		auto* carried = CarriedObject::Get3DCarriedObject(type);
		if (!carried)
			return;
		LHMatrix hand = bones[kHandBone];
		for (int i = 0; i < 3; i++)
		{
			float y = hand.m[3 + i];
			hand.m[i] = -hand.m[i];
			hand.m[3 + i] = -hand.m[6 + i];
			hand.m[6 + i] = -y;
		}
		Part(PartId(e.id, kAttached), e.id, carried, hand);
	}

	// The totem stones on a closed gate, which come down as it opens, or the lights beside one. The
	// game only places them when it draws the gate.
	void GateStones(uint32_t id, AnimatedStatic& gate, LH3DObject& g, LH3DMesh& mesh)
	{
		auto kind = static_cast<const GAnimatedStaticInfo*>(gate.info) - GAnimatedStaticInfo::Infos;
		bool plinth = kind == ANIMATED_STATIC_INFO_GATE_STONE_PLINTH;
		if (plinth ? gate.State != AnimatedStatic::STATE_CLOSED && !gate.IsTransition()
		           : kind != ANIMATED_STATIC_INFO_NORS_GATE)
			return;
		for (int i = 0; i < ANIMATED_STATIC_GATE_STONE_COUNT; i++)
		{
			auto* stone = gate.GateStones[i];
			auto* own = stone ? stone->GetMesh() : nullptr;
			if (!own)
				continue;
			LHMatrix at = stone->matrix;
			if (plinth)
			{
				float height = own->BoundingBox.size.y * 2, down = 0;
				if (auto* anim = g.GetCurrentAnim(); anim && gate.State != AnimatedStatic::STATE_CLOSED)
					down = 7.15f * height * g.GetCurrentCycleTime() / (anim->Duration - 3.f); // GATE_STONE_RISE_SCALE
				at = g.matrix;
				at.GetPos().y += mesh.BoundingBox.size.y * 2 + height * i - down - ANIMATED_STATIC_GATE_STONE_SINK;
			}
			Part(PartId(id, 1 + i), id, stone, at);
		}
	}

	// How far the game would have moved the animation in this frame.
	static long Elapsed(Living& living, const LH3DAnim& anim, bool moves)
	{
		auto& game = *GGame::g_game;
		if (!moves)
			return game.TimeInc;
		float distance = (float)(living.speed * game.RenderTimeInc) / (living.GetScale() * 655350.0f);
		return anim.Distance > 0 ? (long)(distance / anim.Distance * anim.Duration) : 0;
	}
};

Store store;

// The advisors, the family and their eyes are drawn separately from the landscape.
void Specials(Packet& p, GGame& game)
{
	for (auto* v = SuperVillager::g_first; v; v = v->Next)
		store.Actor(*v);
	if (Intro::FireBall && Intro::FireBall->State != CHEVEAUX_DE_FEU_STATE_GONE)
	{
		auto& at = Intro::FireBall->Pos;
		p.glows.push_back({{at.x, at.y, at.z}});
	}
	if (auto* control = game.help_system ? game.help_system->DudeControl : nullptr)
		for (int i = 0; i < HELPDUDE_LAST; i++)
		{
			auto* advisor = control->Dudes[i];
			if (advisor && control->States[i] != HELPDUDE_CONTROL_STATE_HOME && advisor->Object)
				store.Complex(wire::kAdvisorId + i, wire::kBonesOverlay, *advisor->Object);
		}
}

// Things that something else places. Most are not on the land's own lists meanwhile.
void Loose(Packet& p, GGame& game)
{
	if (auto* hand = VisibleHand(game))
	{
		store.shapes.Update(p, store.meshes, *hand);
		store.Complex(wire::kHandId, 0, *hand->Get3DObject());
		if (auto* held = hand->HeldObject)
		{
			auto* seed = dynamic_cast<SpellSeed*>(held);
			if (!seed || (seed->DrawnInHand && seed->IsG3DObjectDrawnInHand()))
				store.Add(*held, How::Loose);
		}
	}
	for (int i = 0; i < PhysicsObject::NumObjects; i++)
	{
		auto& thrown = PhysicsObject::Objects[i];
		if (thrown.object && !thrown.Physics.Frozen &&
		    thrown.Physics.Matrix.GetPos().y > -thrown.Physics.Radius)
			store.Add(*thrown.object, How::Loose);
	}
	if (PhysicsObject::PredictionActive && PhysicsObject::PredictionObject)
		store.Add(*PhysicsObject::PredictionObject, How::Loose);
	for (auto* root = FallingRoot::g_first; root; root = root->Next)
		Extra(root->Object);
	for (auto& thing : extras)
		store.Add(thing);
}

void Block(const GameBlock& block)
{
	for (int i = 0; i < block.size; i++)
		if (auto* object = block.array[i])
			store.Add(*object, How::Undrawn);
}

void Land(GGame& game)
{
	for (int i = 0; i < GLandscape::DrawObjectCount; i++)
		if (auto* object = GLandscape::DrawObjectActive[i] ? GLandscape::DrawObjects[i] : nullptr)
			store.Add(*object, How::Drawn);
	for (auto* node = game.GameLists.objects.GetStart(); node; node = node->next.Get())
		store.Add(*node->payload, How::Drawn);
	// A chest is not on the land while it falls, nor at first when it has fallen.
	for (auto* reward = Reward::FirstDrawn; reward; reward = reward->NextDrawn)
		if (reward->State == REWARD_STATE_FALLING || reward->InsertPending)
			store.Add(*reward, How::Drawn);
	FOREACH_LH_LIST_HEAD(Whale, whale, game.GameLists.whales)
	{
		store.Add(*whale, How::Drawn);
	}
	for (auto& row : GameBlocks)
		for (auto* block : row)
			if (block)
				Block(*block);
	Block(GameBlock::Everywhere);
}
} // namespace

void Extra(LH3DObject* object, const LH3DCreature* owner, int part)
{
	auto* mesh = object ? object->GetMesh() : nullptr;
	if (!mesh || !Active() || (owner && !owner->creature))
		return;
	ExtraThing t{};
	t.object = object;
	t.mesh = mesh;
	t.matrix = object->matrix;
	t.colour = object->color;
	if (owner)
	{
		t.owner = Id(*owner->creature);
		t.id = PartId(t.owner, part);
		if (part >= 3)
			t.flags = wire::kEntityColour; // The skin's.
		// The game shades the second lid with the light on the first.
		if (part == 4)
			for (auto& other : extras)
				if (other.id == PartId(t.owner, 3))
					t.colour = other.colour;
	}
	else
	{
		int times = std::count_if(extras.begin(), extras.end(), [&](auto& other) { return other.object == object; });
		t.id = extraIds.try_emplace({object, times}, kExtraId + extraIds.size()).first->second;
		if (object->IsDrawWithGlobalAlpha())
			t.flags = wire::kEntityColour;
		if (t.flags && !(t.colour >> 24))
			return;
		if (object->IsAnimated())
		{
			t.flags |= wire::kEntityPosed;
			auto&           animated = static_cast<LH3DAnimatedObject&>(*object);
			static Skeleton skeleton;
			if (skeleton.Pose(animated, *mesh, object->matrix, animated.CurrentCycleTime))
				t.bones.assign(skeleton.bones, skeleton.bones + skeleton.count);
		}
	}
	extras.push_back(std::move(t));
}

void Collar(LH3DObject* object, int leash)
{
	// Of an evil creature, the rope that it has first, and of a good one. The renderer knows the rope's
	// by its signature, which all three have.
	static const char* const kNames[] = {"Misc_leash_Evil", nullptr, "Misc_leash_Good"};
	size_t                   before = extras.size();
	Extra(object);
	if (extras.size() > before)
		extras.back().name = kNames[leash];
}

CHand* VisibleHand(GGame& game)
{
	if (game.PlayerIndex >= std::size(game.players) || game.MyNetworkPlayerID >= MAX_PLAYER_INTERFACES)
		return nullptr;
	auto* ui = game.MyInterface();
	auto* hand = ui ? ui->GetRenderHand() : nullptr;
	if (!hand || !hand->Get3DObject() || hand->SpriteCursor || SetupBox::Showing || !ui->IsActive() ||
	    (!hand->Inactive && (hand->CurrentState == HAND_STATES_INVISIBLE || hand->CursorOn)))
		return nullptr;
	return hand;
}

void Scene(Packet& p, GGame& game)
{
	static std::string land;
	static uint32_t    created = 0, turn = 0;
	// Another land or a saved game, where the same ids can be of other objects.
	if (land != GLandscape::Filename || game.data.NumCreatedObjects < created || game.data.GetGameTurn() < turn)
	{
		store.Clear();
		extraIds.clear();
		p.header.flags |= wire::kPresentReset;
	}
	land = GLandscape::Filename;
	created = game.data.NumCreatedObjects;
	turn = game.data.GetGameTurn();
	// The land stands still while the game shows something else, such as the temple.
	if (game.ViewMode == GAME_VIEW_MODE_WORLD)
	{
		store.Begin(p);
		Specials(p, game);
		Loose(p, game);
		Land(game);
		for (auto* print = LH3DJustFootPrint::g_first; print; print = print->Next)
			if (print->Mesh)
				store.Leave(*print->Mesh, print->Matrix, print->UseAlpha);
		store.End();
	}
	extras.clear();
}
} // namespace bw1::bridge
