// Shared layout of the fixed-function (Direct3D 7 emulation) uniform block.
//
// The C++ mirror is compat/shaders/ff_uniforms.h. Every member is a float4, uint4 or
// float4x4, so the block is a sequence of consecutive 16-byte rows with no HLSL packing
// surprises. Keep both files in step; ff_uniforms.h static_asserts the offsets below.
//
// Matrix convention: the 16 floats of each matrix are the D3D memory layout (the
// D3DMATRIX _11.._44 order, row-major in memory). With `pack_matrix(column_major)`,
// HLSL reads memory register C as column C, so a float4x4 `m` built from that memory
// holds m[R][C] = D3D_M[C][R], i.e. m is the transpose of the D3D matrix. Therefore:
//     mul(m, v)  ==  transpose(D3D_M) * v  ==  v * D3D_M  (the D3D row-vector product)
// which is what the WGSL `m * v` computed. Use `mul(M, v)` (not `mul(v, M)`) everywhere.
#pragma pack_matrix(column_major)

// Byte offsets (for ff_uniforms.h):
//   world 0, view 64, proj 128, normal_mat 192, rt 256, flags 272, alpha_fog 288,
//   fog_color 304, ambient 320, tfactor 336, mat_diffuse 352, mat_ambient 368,
//   mat_specular 384, mat_emissive 400, mat_power 416, color_src 432, lights 448
//   (8 x 128), stages 1472 (2 x 112), total 1696.

// Flag bits in FFUniforms.flags.x.
static const uint F_PRETRANSFORMED = 1u;
static const uint F_LIGHTING = 2u;
static const uint F_HAS_NORMAL = 4u;
static const uint F_HAS_DIFFUSE = 8u;
static const uint F_HAS_SPECULAR = 16u;
static const uint F_SPECULAR_ENABLE = 32u;
static const uint F_LOCAL_VIEWER = 64u;
static const uint F_NORMALIZE = 128u;
static const uint F_COLORKEY = 256u;
static const uint F_ALPHATEST = 512u;
static const uint F_FOG = 1024u;
static const uint F_COLOR_VERTEX = 2048u;
static const uint F_CLEAR = 4096u;

struct FFLight {
    uint4 kind;        // x: type (0 off, 1 point, 2 spot, 3 directional)
    float4 diffuse;
    float4 specular;
    float4 ambient;
    float4 position;   // view space
    float4 direction;  // view space, normalized, pointing from the light
    float4 params;     // range, falloff, att0, att1
    float4 params2;    // att2, cos(theta/2), cos(phi/2), 0
};

struct FFStage {
    uint4 ops;         // colorop, colorarg1, colorarg2, alphaop
    uint4 ops2;        // alphaarg1, alphaarg2, texcoord index (+ texgen << 16), has texture
    uint4 tt;          // texture transform count, projected, 0, 0
    float4x4 texmat;
};

struct FFUniforms {
    float4x4 world;
    float4x4 view;
    float4x4 proj;
    float4x4 normal_mat;
    float4 rt;             // target width, height, viewport w, viewport h
    uint4 flags;           // x: bits, y: alpha func, z: fog mode, w: fog table source
    float4 alpha_fog;      // alpha ref, fog start, fog end, fog density
    float4 fog_color;
    float4 ambient;
    float4 tfactor;
    float4 mat_diffuse;
    float4 mat_ambient;
    float4 mat_specular;
    float4 mat_emissive;
    float4 mat_power;
    uint4 color_src;       // diffuse, ambient, specular, emissive source (0 material, 1 color1, 2 color2)
    FFLight lights[8];
    FFStage stages[2];
};

// Same block for both stages, bound as uniform slot 0 of each (SDL_gpu HLSL rules):
// vertex uniform buffers live in space1, fragment uniform buffers in space3.
cbuffer FFVertexUniforms : register(b0, space1)
{
    FFUniforms ff_vs_u;
};

cbuffer FFFragmentUniforms : register(b0, space3)
{
    FFUniforms ff_fs_u;
};
