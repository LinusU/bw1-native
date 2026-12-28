// The sprites and ribbons of the game's particles and lights, taken where the game draws them.
#include "bridge.h"
#include "extra.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "Black/Game.h"
#include "Lionhead/LH3DLib/development/LH3DMaterial.h"
#include "Lionhead/LH3DLib/development/LH3DRender.h"
#include "Lionhead/LH3DLib/development/LH3DSky.h"
#include "Lionhead/LH3DLib/development/LH3DSprite.h"
#include "Lionhead/LH3DLib/development/LH3DStorm.h"
#include "Lionhead/LH3DLib/development/LH3DTech.h"
#include "Lionhead/LH3DLib/development/LH3DTexture.h"
#include "Lionhead/LH3DLib/development/LHMatrix.h"

namespace bw1::bridge
{
namespace
{
// What has been drawn since the last frame.
std::vector<wire::Quad>         quads;
std::vector<wire::Rain>         rain;
std::vector<const LH3DTexture*> textures;
const LH3DSprite*               last; // The sprite that the last of them is of.

// Fills in what a material says of a quad. Returns whether it can be shown.
bool Material(const LH3DMaterial* material, wire::Quad& quad)
{
	// The temple's rooms have effects of their own, and only the game's picture shows them.
	if (!material || !GGame::g_game || GGame::g_game->ViewMode != GAME_VIEW_MODE_WORLD)
		return false;
	quad.flags = 0;
	if (material->render_mode >= LH3DMaterial::LH3D_MATERIAL_RENDER_MODE_ALPHA_TEXTURED_ALPHA_ADDITIF_CHROMA &&
	    material->render_mode <= LH3DMaterial::LH3D_MATERIAL_RENDER_MODE_ALPHA_TEXTURED_ALPHA_ADDITIF_NZ)
		quad.flags |= wire::kQuadAdded;
	if (LH3DRender::g_render_states[D3DRENDERSTATE_ZFUNC] == D3DCMP_ALWAYS)
		quad.flags |= wire::kQuadOnTop;
	quad.texture = ~0u;
	const LH3DTexture* texture = material->texture;
	if (!texture)
		return true;
	// What the game draws into its own textures, the renderer cannot read.
	if (!strstr(texture->Name, ".raw") && !strstr(texture->Name, ".RAW"))
		return false;
	auto found = std::find(textures.begin(), textures.end(), texture);
	quad.texture = found - textures.begin();
	if (found == textures.end())
		textures.push_back(texture);
	return true;
}

// The sprite's four corners in its own plane, turned by `corner`.
template <class F> void Add(const LH3DSprite& sprite, F&& corner)
{
	wire::Quad out{};
	LH3DColor colour = sprite.colour;
	if (!colour.a || !Material(sprite.UseMaterial ? sprite.material : LH3DRender::g_current_active_material, out))
		return;
	const float height = sprite.Size * sprite.Aspect;
	const float size = 1.0f / (std::max<int>)(sprite.FramesPerRow, 1);
	const float u = (sprite.Frame % (std::max<int>)(sprite.FramesPerRow, 1)) * size;
	const float v = (sprite.Frame / (std::max<int>)(sprite.FramesPerRow, 1)) * size;
	for (int i = 0; i < 4; i++)
	{
		// From the top left, row by row.
		const int right = i & 1, down = i >> 1;
		const LHPoint at = corner((right ? sprite.Size : -sprite.Size) - sprite.OffsetX,
		                          (down ? -height : height) - sprite.OffsetY);
		out.corner[i][0] = at.x;
		out.corner[i][1] = at.y;
		out.corner[i][2] = at.z;
		out.uv[i][0] = u + right * size;
		out.uv[i][1] = v + down * size;
		out.colour[i] = colour.GetColor();
	}
	out.specular = LH3DColor(sprite.specular).GetColor() & 0xffffff;
	quads.push_back(out);
	last = &sprite;
}
} // namespace

void Sprite(const LH3DSprite& sprite)
{
	const float s = sinf(sprite.angle), c = cosf(sprite.angle);
	if (sprite.Horizontal)
	{
		// Its far side, up the picture, is the one towards negative z.
		Add(sprite, [&](float x, float y) {
			const float z = -y;
			return LHPoint(sprite.pos.x + x * c - z * s, sprite.pos.y, sprite.pos.z + x * s + z * c);
		});
		return;
	}
	const float* m = &LH3DTech::g_world_to_camera.GetVectorX().x;
	const LHPoint right(m[0], m[3], m[6]), up(m[1], m[4], m[7]);
	Add(sprite, [&](float x, float y) {
		const float across = x * c + y * s, above = -x * s + y * c;
		return LHPoint(sprite.pos.x + right.x * across + up.x * above,
		               sprite.pos.y + right.y * across + up.y * above,
		               sprite.pos.z + right.z * across + up.z * above);
	});
}

void SpriteOn(const LH3DSprite& sprite, const LHMatrix& matrix, bool upright)
{
	Add(sprite, [&](float x, float y) {
		LHPoint at;
		matrix.TransformPoint(at, upright ? LHPoint(x, y, 0.0f) : LHPoint(x, 0.0f, -y));
		return at;
	});
}

void Forget(const LH3DSprite& sprite)
{
	if (last == &sprite && !quads.empty())
		quads.pop_back();
	last = nullptr;
}

void Triangles(long points, const LHPoint* positions, const LH3DColor* colours, int stride, const float* uvs,
               long triangles, const long* indices, const LH3DMaterial* material, float v_scroll)
{
	wire::Quad out{};
	if (!Material(material, out))
		return;
	for (long i = 0; i < triangles; i++)
	{
		const long* at = indices + 3 * i;
		// Two that are next to each other in a strip make one quad.
		const bool two = i + 1 < triangles && at[3] == at[1] && at[5] == at[2];
		const long four[4] = {at[0], at[1], at[2], two ? at[4] : at[2]};
		i += two;
		for (int k = 0; k < 4; k++)
		{
			const long point = four[k];
			if (point < 0 || point >= points)
				return;
			out.corner[k][0] = positions[point].x;
			out.corner[k][1] = positions[point].y;
			out.corner[k][2] = positions[point].z;
			out.uv[k][0] = uvs[2 * point];
			out.uv[k][1] = uvs[2 * point + 1] + v_scroll;
			out.colour[k] = LH3DColor(colours[stride * point]).GetColor();
		}
		quads.push_back(out);
	}
	last = nullptr;
}

void Rain(float x, float ground, float z, int alpha, float height)
{
	if (GGame::g_game && GGame::g_game->ViewMode == GAME_VIEW_MODE_WORLD)
		rain.push_back({{x, ground, z}, alpha / 255.0f, height});
}

// The storms' shade and the overcast of scripts, where the camera looks. The original throws the
// shade onto the land as a shadow.
static float Gloom()
{
	float       gloom = std::clamp(LH3DSky::overcast, 0.0f, 1.0f);
	const auto& focus = LH3DTech::g_camera.foc;
	for (auto* storm = LH3DStorm::first; storm; storm = storm->Next)
	{
		if (storm->Killed)
			continue;
		const float outer = storm->OuterRadius, inner = storm->InnerRadius;
		const float distance = hypotf(focus.x - storm->Pos.x, focus.z - storm->Pos.z);
		if (distance >= outer)
			continue;
		const float within = distance <= inner ? 1.0f : (outer - distance) / (outer - inner);
		gloom = (std::max)(gloom, std::clamp((storm->Info.Shade + 0.7f) * storm->Intensity, 0.0f, 1.0f) * within);
	}
	return gloom;
}

void Effects(Packet& p)
{
	p.rain.swap(rain);
	rain.clear();
	p.gloom = GGame::g_game ? Gloom() : 0;
	p.quads.swap(quads);
	quads.clear();
	for (auto* texture : textures)
	{
		wire::FxTexture out{};
		snprintf(out.name, sizeof(out.name), "%s", texture->Name);
		p.textures.push_back(out);
	}
	textures.clear();
	last = nullptr;
}
} // namespace bw1::bridge
