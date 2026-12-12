// C++ mirror of the fixed-function uniform block declared in compat/shaders/ff_common.hlsli.
// Fill it in the renderer and push the same bytes to vertex uniform slot 0 and fragment
// uniform slot 0 (SDL_PushGPUVertexUniformData / SDL_PushGPUFragmentUniformData).
//
// Matrices are stored in D3D memory layout (D3DMATRIX _11.._44, row-major in memory), the
// same as the HLSL side expects. Do not transpose them on upload.
#ifndef BW1_COMPAT_SHADERS_FF_UNIFORMS_H
#define BW1_COMPAT_SHADERS_FF_UNIFORMS_H

#include <cstddef>
#include <cstdint>

struct FFLight {
    uint32_t kind[4];      // x: type (0 off, 1 point, 2 spot, 3 directional)
    float diffuse[4];
    float specular[4];
    float ambient[4];
    float position[4];     // view space
    float direction[4];    // view space, normalized, pointing from the light
    float params[4];       // range, falloff, att0, att1
    float params2[4];      // att2, cos(theta/2), cos(phi/2), 0
};

struct FFStage {
    uint32_t ops[4];       // colorop, colorarg1, colorarg2, alphaop
    uint32_t ops2[4];      // alphaarg1, alphaarg2, texcoord index (+ texgen << 16), has texture
    uint32_t tt[4];        // texture transform count, projected, 0, 0
    float texmat[16];      // D3D memory layout
};

struct FFUniforms {
    float world[16];       // D3D memory layout
    float view[16];
    float proj[16];
    float normal_mat[16];
    float rt[4];           // target width, height, viewport w, viewport h
    uint32_t flags[4];     // x: bits, y: alpha func, z: fog mode, w: fog table source
    float alpha_fog[4];    // alpha ref, fog start, fog end, fog density
    float fog_color[4];
    float ambient[4];
    float tfactor[4];
    float mat_diffuse[4];
    float mat_ambient[4];
    float mat_specular[4];
    float mat_emissive[4];
    float mat_power[4];
    uint32_t color_src[4]; // diffuse, ambient, specular, emissive source (0 material, 1 color1, 2 color2)
    FFLight lights[8];
    FFStage stages[2];
};

static_assert(sizeof(FFLight) == 128, "FFLight must match the HLSL cbuffer layout");
static_assert(sizeof(FFStage) == 112, "FFStage must match the HLSL cbuffer layout");
static_assert(offsetof(FFUniforms, world) == 0, "ff_common.hlsli: world");
static_assert(offsetof(FFUniforms, view) == 64, "ff_common.hlsli: view");
static_assert(offsetof(FFUniforms, proj) == 128, "ff_common.hlsli: proj");
static_assert(offsetof(FFUniforms, normal_mat) == 192, "ff_common.hlsli: normal_mat");
static_assert(offsetof(FFUniforms, rt) == 256, "ff_common.hlsli: rt");
static_assert(offsetof(FFUniforms, flags) == 272, "ff_common.hlsli: flags");
static_assert(offsetof(FFUniforms, alpha_fog) == 288, "ff_common.hlsli: alpha_fog");
static_assert(offsetof(FFUniforms, fog_color) == 304, "ff_common.hlsli: fog_color");
static_assert(offsetof(FFUniforms, ambient) == 320, "ff_common.hlsli: ambient");
static_assert(offsetof(FFUniforms, tfactor) == 336, "ff_common.hlsli: tfactor");
static_assert(offsetof(FFUniforms, mat_diffuse) == 352, "ff_common.hlsli: mat_diffuse");
static_assert(offsetof(FFUniforms, mat_ambient) == 368, "ff_common.hlsli: mat_ambient");
static_assert(offsetof(FFUniforms, mat_specular) == 384, "ff_common.hlsli: mat_specular");
static_assert(offsetof(FFUniforms, mat_emissive) == 400, "ff_common.hlsli: mat_emissive");
static_assert(offsetof(FFUniforms, mat_power) == 416, "ff_common.hlsli: mat_power");
static_assert(offsetof(FFUniforms, color_src) == 432, "ff_common.hlsli: color_src");
static_assert(offsetof(FFUniforms, lights) == 448, "ff_common.hlsli: lights");
static_assert(offsetof(FFUniforms, stages) == 1472, "ff_common.hlsli: stages");
static_assert(sizeof(FFUniforms) == 1696, "ff_common.hlsli: total size");

// Flag bits in FFUniforms::flags[0]; same values as ff_common.hlsli.
enum : uint32_t {
    FF_PRETRANSFORMED = 1u,
    FF_LIGHTING = 2u,
    FF_HAS_NORMAL = 4u,
    FF_HAS_DIFFUSE = 8u,
    FF_HAS_SPECULAR = 16u,
    FF_SPECULAR_ENABLE = 32u,
    FF_LOCAL_VIEWER = 64u,
    FF_NORMALIZE = 128u,
    FF_COLORKEY = 256u,
    FF_ALPHATEST = 512u,
    FF_FOG = 1024u,
    FF_COLOR_VERTEX = 2048u,
    FF_CLEAR = 4096u,
};

#endif  // BW1_COMPAT_SHADERS_FF_UNIFORMS_H
