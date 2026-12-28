// Whether the host's entities are what the game draws, see check.h.
//
// The report goes to the file BW1_BRIDGE_CHECK_REPORT, again every 120 frames. It counts frames:
// first the meshes that the game drew at a place where the host has none, with the functions that
// drew them, then the entities that were in view and in range but were not drawn.
#include "check.h"
#include "bridge.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <typeinfo>
#include <unordered_map>
#include <vector>

#include <cxxabi.h>
#include <dlfcn.h>
#include <execinfo.h>

#include "Black/Game.h"
#include "Black/Game3DObject.h"
#include "Black/JCGameBlock.h"
#include "Black/Landscape.h"
#include "Black/Object.h"
#include "Lionhead/LH3DLib/development/LH3DAnimatedObject.h"
#include "Lionhead/LH3DLib/development/LH3DComplexObject.h"
#include "Lionhead/LH3DLib/development/LH3DIsland.h"
#include "Lionhead/LH3DLib/development/LH3DMesh.h"
#include "Lionhead/LH3DLib/development/LH3DObject.h"
#include "Lionhead/LH3DLib/development/LH3DPrimitive.h"
#include "Lionhead/LH3DLib/development/LH3DSubMesh.h"
#include "Lionhead/LH3DLib/development/LH3DTech.h"

extern float DISTANCE_LOD_4;

namespace bw1::bridge
{
namespace
{
struct Stack
{
	void* at[14];
	int   depth = 0;
};

struct Drawn
{
	LH3DObject* object; // Null when the primitive is of another one.
	int         mesh;   // In AllMeshes.g3d or -1.
	LHPoint     at;
	LHPoint     root; // Of the bones of a complex object.
	Stack       stack;
};

struct Missing
{
	int     frames = 0, draws = 0;
	LHPoint at;
};

struct Held
{
	wire::Entity entity;
	int          visible = 0, drawn = 0;
};

std::vector<Drawn>                              frame;
std::unordered_map<const LH3DObject*, Stack>    queued;
std::map<std::string, Missing>                  missing;
std::unordered_map<uint32_t, Held>              held;
std::unordered_map<const LH3DPrimitive*, int>   owners;
const void*                                     pack = nullptr;
int                                             frames = 0;

int MeshOf(const LH3DPrimitive* primitive)
{
	if (pack != LH3DMesh::g_pack)
	{
		pack = LH3DMesh::g_pack;
		owners.clear();
		for (int i = 0; pack && i < LH3DMesh::g_pack->MeshCount; i++)
			if (auto* mesh = LH3DMesh::g_pack->Meshes[i])
				for (int j = 0; j < mesh->SubmeshCount; j++)
					for (int k = 0; k < mesh->submeshes[j]->NumPrimitives; k++)
						owners[mesh->submeshes[j]->primitives_[k]] = i;
	}
	auto it = owners.find(primitive);
	return it == owners.end() ? -1 : it->second;
}

int IndexOf(LH3DMesh* mesh)
{
	return mesh && mesh->SubmeshCount > 0 && mesh->submeshes[0]->NumPrimitives > 0
	           ? MeshOf(mesh->submeshes[0]->primitives_[0])
	           : -1;
}

bool Has(LH3DMesh* mesh, const LH3DPrimitive* primitive)
{
	for (int j = 0; mesh && j < mesh->SubmeshCount; j++)
		for (int k = 0; k < mesh->submeshes[j]->NumPrimitives; k++)
			if (mesh->submeshes[j]->primitives_[k] == primitive)
				return true;
	return false;
}

std::string Name(const char* symbol)
{
	int   status = 0;
	char* plain = abi::__cxa_demangle(symbol, nullptr, nullptr, &status);
	std::string name = plain ? plain : symbol;
	free(plain);
	return name.substr(0, name.find('('));
}

// The callers up to the frame's own, without the engine's internals.
std::string Callers(const Drawn& d)
{
	std::string result;
	auto        stack = d.stack;
	for (int i = 2; i < stack.depth; i++)
	{
		Dl_info info;
		if (!dladdr(stack.at[i], &info) || !info.dli_sname)
			continue;
		auto name = Name(info.dli_sname);
		if (auto it = queued.find(d.object); name == "LH3DRender::DrawSortedObjects" && it != queued.end())
		{
			stack = it->second;
			i = 1;
			result += " (sorted)";
			continue;
		}
		if (name.find("GGame::") == 0 || name == "main")
			break;
		if (name.find("LH3DPrimitive::") == 0 || name.find("LH3DSubMesh::") == 0 || name.find("LH3DMesh::") == 0)
			continue;
		result += (result.empty() ? "" : " < ") + name;
	}
	return result;
}

std::unordered_map<uint32_t, Object*> Objects()
{
	std::unordered_map<uint32_t, Object*> result;
	auto add = [&](const GameBlock& block)
	{
		for (int i = 0; i < block.size; i++)
			if (auto* object = block.array[i])
				result[object->ObjectCreationIndex + 1] = object;
	};
	for (auto& row : GameBlocks)
		for (auto* block : row)
			if (block)
				add(*block);
	add(GameBlock::Everywhere);
	return result;
}

// The test of LH3DMeshedObject::AddDrawing, a little stricter so that only clear cases count.
bool Visible(LH3DObject& g)
{
	auto* mesh = g.GetMesh();
	if (!mesh || g.GetDontDraw())
		return false;
	auto&   box = mesh->GetBoundingBox();
	LHPoint centre = box.centre;
	g.matrix.TransformPoint(centre);
	auto& cam = LH3DTech::g_camera;
	LHPoint view = cam.foc - cam.pos, to = centre - cam.pos;
	float   length = std::sqrt(view.x * view.x + view.y * view.y + view.z * view.z);
	float   distance = std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
	float   forward = (view.x * to.x + view.y * to.y + view.z * to.z) / length;
	if (forward <= LH3DTech::GetNearClipping() || distance <= 0)
		return false;
	// Its centre in the middle of the picture's height.
	if (std::acos((std::min)(1.f, forward / distance)) > cam.fov * .3f)
		return false;
	float radius = box.DiagonalLength * .5f * g.scale;
	if (g.IsDisappear() &&
	    distance > .8f * DISTANCE_LOD_4 * (std::min)(5.f, LH3DTech::g_level_of_detail * radius * (g.importance + 1)))
		return false;
	return distance < .8f * LH3DIsland::g_distance_vanish;
}

void Report()
{
	static const char* path = getenv("BW1_BRIDGE_CHECK_REPORT");
	FILE*              out = path ? fopen(path, "w") : nullptr;
	if (!out)
		return;
	int visible = 0, matched = 0;
	for (auto& [id, h] : held)
		visible += h.visible > 0, matched += h.drawn > 0;
	fprintf(out, "%d frames, %zu entities, %d of them in view at some time, %d drawn\n", frames, held.size(), visible,
	        matched);
	fprintf(out, "\nDrawn by the game, not sent:\n", frames);
	for (auto& [what, m] : missing)
		fprintf(out, "%6d frames %7d draws  %s  at %.1f %.1f %.1f\n", m.frames, m.draws, what.c_str(), m.at.x, m.at.y,
		        m.at.z);
	auto objects = Objects();
	std::map<std::string, std::vector<uint32_t>> never;
	for (auto& [id, h] : held)
	{
		if (h.visible < 30 || h.drawn * 2 > h.visible)
			continue;
		auto it = objects.find(id);
		char text[256];
		auto type = it == objects.end() ? std::string("part") : Name(typeid(*it->second).name());
		if (it == objects.end() && !(id & 0x80000000u))
			type = "object not on the land";
		snprintf(text, sizeof(text), "%s, mesh %d, type %d", type.c_str(), h.entity.mesh, h.entity.object_type);
		never[text].push_back(id);
	}
	fprintf(out, "\nSent and in view, not drawn by the game in most of these frames:\n");
	for (auto& [what, ids] : never)
	{
		auto& h = held[ids[0]];
		fprintf(out, "%4zu of %s: id %u drawn in %d of %d frames at %.1f %.1f %.1f cut %.2f\n", ids.size(), what.c_str(),
		        ids[0], h.drawn, h.visible, h.entity.matrix[9], h.entity.matrix[10], h.entity.matrix[11], h.entity.cut);
	}
	fprintf(out, "\nAll entities:\n");
	std::map<std::string, std::pair<int, uint32_t>> classes;
	for (auto& [id, h] : held)
	{
		auto it = objects.find(id);
		auto type = it == objects.end() ? std::string("other") : Name(typeid(*it->second).name());
		auto text = type + (it == objects.end() ? "" : ", type " + std::to_string(h.entity.object_type)) +
		            (h.entity.mesh > 0 ? "" : ", mesh " + std::to_string(h.entity.mesh));
		auto& c = classes[text];
		++c.first;
		c.second = id;
	}
	for (auto& [what, c] : classes)
		fprintf(out, "%5d %s, such as id %u\n", c.first, what.c_str(), c.second);
	fclose(out);
}
} // namespace

void Drew(const LH3DPrimitive* primitive)
{
	Drawn d{};
	auto* object = LH3DObject::g_current_object_in_draw;
	bool  own = object && Has(object->GetMesh(), primitive);
	d.mesh = MeshOf(primitive);
	if (!own && object && (object->IsHuman() || object->IsAnimated()))
		// It may have other meshes for greater distances.
		for (auto* mesh : static_cast<LH3DAnimatedObject*>(object)->Meshes)
			if (Has(mesh, primitive))
			{
				own = true;
				d.mesh = IndexOf(object->GetMesh());
				break;
			}
	d.object = own ? object : nullptr;
	if (own)
	{
		d.at = object->matrix.GetPos();
		if (object->IsComplex())
			if (auto* bones = static_cast<LH3DComplexObject*>(object)->BoneMatrices)
				d.root = bones[0].GetPos();
	}
	else
	{
		LHMatrix m = *LH3DTech::g_current_matrix;
		m.PostMultiply(LH3DTech::g_clipping_to_world);
		d.at = m.GetPos();
	}
	for (auto i = frame.size(); i-- > 0 && i + 8 > frame.size();)
		if (frame[i].object == d.object && frame[i].mesh == d.mesh && frame[i].at.GetDistanceSq(d.at) < 1e-4f)
			return;
	d.stack.depth = backtrace(d.stack.at, 14);
	frame.push_back(d);
}

void Queued(const LH3DObject* object)
{
	auto& stack = queued[object];
	stack.depth = backtrace(stack.at, 14);
}

void Check(const Packet& p)
{
	std::vector<Drawn> drawn;
	drawn.swap(frame);
	struct Clear
	{
		~Clear() { queued.clear(); }
	} clear;
	if (p.header.flags & wire::kPresentReset)
		held.clear();
	for (auto id : p.removed)
		held.erase(id);
	for (auto& e : p.entities)
		held[e.id].entity = e;
	auto* game = GGame::g_game;
	if (!(p.header.flags & wire::kPresentInGame) || game->ViewMode != GAME_VIEW_MODE_WORLD)
		return;
	++frames;
	// By their places, in squares of a metre.
	std::unordered_multimap<uint64_t, Held*> places;
	auto cell = [](float x, float z) { return (uint64_t)(uint32_t)(int)floorf(x) << 32 | (uint32_t)(int)floorf(z); };
	for (auto& [id, h] : held)
		places.emplace(cell(h.entity.matrix[9], h.entity.matrix[11]), &h);
	std::unordered_map<Held*, bool> found;
	std::map<std::string, int>      absent;
	// The hand and the advisors are only bones.
	std::vector<std::pair<int, LHPoint>> bones;
	for (auto* at = p.bones.data(); at < p.bones.data() + p.bones.size();)
	{
		wire::Bones head;
		LHMatrix    root;
		memcpy(&head, at, sizeof(head));
		memcpy(&root, at + sizeof(head), sizeof(root));
		if (head.id >= wire::kHandId)
			bones.emplace_back(head.mesh, root.GetPos());
		at += sizeof(head) + head.count * sizeof(LHMatrix);
	}
	for (auto& d : drawn)
	{
		bool any = false;
		if (d.object && d.object->IsComplex())
			for (auto& [mesh, root] : bones)
				any |= mesh == d.mesh && root.GetDistanceSq(d.root) < .01f;
		for (int i = 0; i < 9; i++)
		{
			auto range = places.equal_range(cell(d.at.x + i % 3 - 1, d.at.z + i / 3 - 1));
			for (auto it = range.first; it != range.second; ++it)
			{
				auto& e = it->second->entity;
				auto  dx = e.matrix[9] - d.at.x, dy = e.matrix[10] - d.at.y, dz = e.matrix[11] - d.at.z;
				// A field sinks into the ground, which its matrix has only while it is drawn.
				if (e.mesh == d.mesh && (e.sink || dy * dy < .01f) && dx * dx + dz * dz < .01f)
					any = found[it->second] = true;
			}
		}
		if (any)
			continue;
		char text[64];
		snprintf(text, sizeof(text), "mesh %4d  ", d.mesh);
		auto  name = text + Callers(d);
		auto& m = missing[name];
		m.at = d.at;
		++m.draws;
		m.frames += !absent[name]++;
	}
	for (auto& [id, object] : Objects())
	{
		auto it = held.find(id);
		if (it == held.end() || !object->Game3dObject)
			continue;
		bool drew = found.count(&it->second);
		if (!drew && !Visible(*object->Game3dObject))
			continue;
		it->second.visible++;
		it->second.drawn += drew;
	}
	if (frames % 120 == 0)
		Report();
}
} // namespace bw1::bridge
