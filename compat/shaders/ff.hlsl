// Fixed-function pipeline emulation (legacy Direct3D 7 semantics). HLSL port of the
// WGSL shader in drydock86 crates/drydock-gfx/src/ff.wgsl. Behaviour is kept line for
// line; see ff_common.hlsli for the uniform block and matrix conventions.
//
// Vertex inputs: TEXCOORD<n> with n = the WGSL @location(n).
//   0 pos      float4   (xyz position, w = rhw for pretransformed vertices)
//   1 normal   float3
//   2 diffuse  UNORM8x4 (read as float4 in 0..1)
//   3 specular UNORM8x4 (read as float4 in 0..1)
//   4 uv0      float2
//   5 uv1      float2
// Textures: tex0/samp0 is texture stage 0, tex1/samp1 is stage 1
// (space2, t0/s0 and t1/s1).

#include "ff_common.hlsli"

Texture2D<float4> tex0 : register(t0, space2);
SamplerState samp0 : register(s0, space2);
Texture2D<float4> tex1 : register(t1, space2);
SamplerState samp1 : register(s1, space2);

struct VIn {
    float4 pos : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float4 diffuse : TEXCOORD2;
    float4 specular : TEXCOORD3;
    float2 uv0 : TEXCOORD4;
    float2 uv1 : TEXCOORD5;
};

struct VOut {
    float4 clip : SV_Position;
    float4 diffuse : TEXCOORD0;
    float4 specular : TEXCOORD1;
    // Per-stage coordinates (after generation and transform), xy + projective w.
    float3 uv0 : TEXCOORD2;
    float3 uv1 : TEXCOORD3;
    float2 fog_depth : TEXCOORD4; // x: vertex fog factor, y: eye depth (or z)
};

float4 ff_src_color(uint sel, float4 mat, float4 c1, float4 c2)
{
    if (sel == 1u) { return c1; }
    if (sel == 2u) { return c2; }
    return mat;
}

float3 ff_stage_coords(uint s, VIn v, float3 cs_pos, float3 cs_n, FFUniforms u)
{
    FFStage st = u.stages[s];
    uint tci = st.ops2.z;
    uint gen = tci >> 16u;
    float4 t;
    if (gen == 1u) {
        t = float4(cs_n, 1.0);
    } else if (gen == 2u) {
        t = float4(cs_pos, 1.0);
    } else if (gen == 3u) {
        float3 e = normalize(cs_pos + float3(0.0, 0.0, 1e-9));
        t = float4(reflect(e, cs_n), 1.0);
    } else {
        float2 src = ((tci & 0xffffu) == 1u) ? v.uv1 : v.uv0;
        t = float4(src, 1.0, 0.0);
    }
    uint count = st.tt.x;
    if (count == 0u) {
        return float3(t.xy, 1.0);
    }
    float4 r = mul(st.texmat, t);
    if (st.tt.y != 0u) {
        // Projected: divide by the last used component.
        float w = r.w;
        if (count == 2u) { w = r.y; }
        if (count == 3u) { w = r.z; }
        return float3(r.xy, w);
    }
    return float3(r.xy, 1.0);
}

VOut vs_main(VIn v)
{
    FFUniforms u = ff_vs_u;
    VOut o;
    uint bits = u.flags.x;
    float4 diffuse = ((bits & F_HAS_DIFFUSE) != 0u) ? v.diffuse : float4(1.0, 1.0, 1.0, 1.0);
    float4 specular = ((bits & F_HAS_SPECULAR) != 0u) ? v.specular : float4(0.0, 0.0, 0.0, 0.0);
    if ((bits & F_PRETRANSFORMED) != 0u) {
        // Screen-space vertex: D3D pixel centres are at integer coordinates.
        float rhw = (v.pos.w > 0.0) ? v.pos.w : 1.0;
        float w = 1.0 / rhw;
        float nx = (v.pos.x + 0.5) / u.rt.x * 2.0 - 1.0;
        float ny = 1.0 - (v.pos.y + 0.5) / u.rt.y * 2.0;
        o.clip = float4(nx * w, ny * w, v.pos.z * w, w);
        o.fog_depth = float2(specular.a, w);
    } else {
        float4 wp = mul(u.world, float4(v.pos.xyz, 1.0));
        float4 vp = mul(u.view, wp);
        float4 clip = mul(u.proj, vp);
        // Pixel-centre convention of the legacy viewport transform.
        clip.x = clip.x + clip.w / u.rt.z;
        clip.y = clip.y - clip.w / u.rt.w;
        o.clip = clip;
        o.fog_depth = float2(specular.a, vp.z);
        if ((bits & F_LIGHTING) != 0u) {
            float3 n = float3(0.0, 0.0, 0.0);
            if ((bits & F_HAS_NORMAL) != 0u) {
                n = mul(u.normal_mat, float4(v.normal, 0.0)).xyz;
                if ((bits & F_NORMALIZE) != 0u) {
                    n = normalize(n);
                }
            }
            bool cv = (bits & F_COLOR_VERTEX) != 0u;
            float4 c1 = diffuse;
            float4 c2 = specular;
            float4 md = u.mat_diffuse;
            float4 ma = u.mat_ambient;
            float4 ms = u.mat_specular;
            float4 me = u.mat_emissive;
            if (cv) {
                md = ff_src_color(u.color_src.x, u.mat_diffuse, c1, c2);
                ma = ff_src_color(u.color_src.y, u.mat_ambient, c1, c2);
                ms = ff_src_color(u.color_src.z, u.mat_specular, c1, c2);
                me = ff_src_color(u.color_src.w, u.mat_emissive, c1, c2);
            }
            float3 amb = u.ambient.rgb;
            float3 dif = float3(0.0, 0.0, 0.0);
            float3 spe = float3(0.0, 0.0, 0.0);
            float3 p = vp.xyz;
            for (uint i = 0u; i < 8u; i++) {
                FFLight li = u.lights[i];
                uint kind = li.kind.x;
                if (kind == 0u) { continue; }
                float3 l = float3(0.0, 0.0, 0.0);
                float att = 1.0;
                if (kind == 3u) {
                    l = -li.direction.xyz;
                } else {
                    float3 d = li.position.xyz - p;
                    float dist = length(d);
                    if (dist > li.params.x) { continue; }
                    l = d / max(dist, 1e-6);
                    att = 1.0 / max(li.params.z + li.params.w * dist + li.params2.x * dist * dist, 1e-6);
                    if (kind == 2u) {
                        float rho = dot(-l, li.direction.xyz);
                        float ct = li.params2.y;
                        float cp = li.params2.z;
                        if (rho <= cp) {
                            att = 0.0;
                        } else if (rho < ct) {
                            att = att * pow((rho - cp) / max(ct - cp, 1e-6), li.params.y);
                        }
                    }
                }
                amb = amb + li.ambient.rgb * att;
                float ndl = max(dot(n, l), 0.0);
                dif = dif + li.diffuse.rgb * ndl * att;
                if ((bits & F_SPECULAR_ENABLE) != 0u && ndl > 0.0) {
                    float3 vdir = float3(0.0, 0.0, -1.0);
                    if ((bits & F_LOCAL_VIEWER) != 0u) {
                        vdir = normalize(-p);
                    }
                    float3 h = normalize(vdir + l);
                    spe = spe + li.specular.rgb * pow(max(dot(n, h), 0.0), u.mat_power.x) * att;
                }
            }
            float3 col = me.rgb + ma.rgb * amb + md.rgb * dif;
            diffuse = float4(clamp(col, float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0)), md.a);
            specular = float4(clamp(ms.rgb * spe, float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0)), specular.a);
        }
    }
    o.diffuse = diffuse;
    o.specular = specular;
    // Camera-space inputs for texture coordinate generation.
    float3 cs_pos = float3(0.0, 0.0, 0.0);
    float3 cs_n = float3(0.0, 0.0, 1.0);
    if ((bits & F_PRETRANSFORMED) == 0u) {
        cs_pos = mul(u.view, mul(u.world, float4(v.pos.xyz, 1.0))).xyz;
        cs_n = normalize(mul(u.normal_mat, float4(v.normal, 0.0)).xyz + float3(0.0, 0.0, 1e-9));
    }
    o.uv0 = ff_stage_coords(0u, v, cs_pos, cs_n, u);
    o.uv1 = ff_stage_coords(1u, v, cs_pos, cs_n, u);
    return o;
}

float4 ff_arg(uint a, float4 diffuse, float4 current, float4 texel, float4 spec, float4 temp, float4 tfactor)
{
    float4 r;
    switch (a & 15u) {
        case 0u: r = diffuse; break;
        case 1u: r = current; break;
        case 2u: r = texel; break;
        case 3u: r = tfactor; break;
        case 4u: r = spec; break;
        case 5u: r = temp; break;
        default: r = current; break;
    }
    if ((a & 16u) != 0u) { r = float4(1.0, 1.0, 1.0, 1.0) - r; }
    if ((a & 32u) != 0u) { r = float4(r.a, r.a, r.a, r.a); }
    return r;
}

float4 ff_op(uint o, float4 a1, float4 a2, float4 diffuse, float4 current, float4 texel, float4 tfactor)
{
    switch (o) {
        case 2u: return a1;
        case 3u: return a2;
        case 4u: return a1 * a2;
        case 5u: return a1 * a2 * 2.0;
        case 6u: return a1 * a2 * 4.0;
        case 7u: return a1 + a2;
        case 8u: return a1 + a2 - float4(0.5, 0.5, 0.5, 0.5);
        case 9u: return (a1 + a2 - float4(0.5, 0.5, 0.5, 0.5)) * 2.0;
        case 10u: return a1 - a2;
        case 11u: return a1 + a2 - a1 * a2;
        case 12u: return lerp(a2, a1, diffuse.a);
        case 13u: return lerp(a2, a1, texel.a);
        case 14u: return lerp(a2, a1, tfactor.a);
        case 15u: return a1 + a2 * (1.0 - texel.a);
        case 16u: return lerp(a2, a1, current.a);
        case 18u: return float4(a1.rgb + a1.a * a2.rgb, a1.a);
        case 19u: return float4(a1.rgb * a2.rgb, a1.a);
        case 20u: return float4(a1.rgb + (1.0 - a1.a) * a2.rgb, a1.a);
        case 21u: return float4((float3(1.0, 1.0, 1.0) - a1.rgb) * a2.rgb, a1.a);
        case 24u: {
            float d = clamp(4.0 * dot(a1.rgb - float3(0.5, 0.5, 0.5), a2.rgb - float3(0.5, 0.5, 0.5)), 0.0, 1.0);
            return float4(d, d, d, d);
        }
        default: return a1;
    }
}

bool ff_compare(uint func, float a, float b)
{
    switch (func) {
        case 1u: return false;
        case 2u: return a < b;
        case 3u: return a == b;
        case 4u: return a <= b;
        case 5u: return a > b;
        case 6u: return a != b;
        case 7u: return a >= b;
        default: return true;
    }
}

float4 ps_main(VOut i) : SV_Target0
{
    FFUniforms u = ff_fs_u;
    uint bits = u.flags.x;
    if ((bits & F_CLEAR) != 0u) {
        return i.diffuse;
    }
    float4 current = i.diffuse;
    float4 temp = float4(0.0, 0.0, 0.0, 0.0);
    float4 t0 = tex0.Sample(samp0, i.uv0.xy / i.uv0.z);
    float4 t1 = tex1.Sample(samp1, i.uv1.xy / i.uv1.z);
    bool keyed = false;
    for (uint s = 0u; s < 2u; s++) {
        FFStage st = u.stages[s];
        uint cop = st.ops.x;
        // A null texture with D3DTA_TEXTURE as COLORARG1 ends the cascade.
        if (cop <= 1u || (st.ops2.w == 0u && st.ops.y == 2u)) { break; }
        float4 texel = float4(1.0, 1.0, 1.0, i.diffuse.a);
        if (st.ops2.w != 0u) {
            texel = (s == 0u) ? t0 : t1;
            if ((bits & F_COLORKEY) != 0u && texel.a == 0.0) {
                keyed = true;
            }
        }
        float4 c = ff_op(cop,
            ff_arg(st.ops.y, i.diffuse, current, texel, i.specular, temp, u.tfactor),
            ff_arg(st.ops.z, i.diffuse, current, texel, i.specular, temp, u.tfactor),
            i.diffuse, current, texel, u.tfactor);
        float a = current.a;
        uint aop = st.ops.w;
        if (aop > 1u) {
            a = ff_op(aop,
                ff_arg(st.ops2.x, i.diffuse, current, texel, i.specular, temp, u.tfactor),
                ff_arg(st.ops2.y, i.diffuse, current, texel, i.specular, temp, u.tfactor),
                i.diffuse, current, texel, u.tfactor).a;
        }
        current = clamp(float4(c.rgb, a), float4(0.0, 0.0, 0.0, 0.0), float4(1.0, 1.0, 1.0, 1.0));
    }
    if (keyed) {
        discard;
    }
    if ((bits & F_SPECULAR_ENABLE) != 0u) {
        current = float4(clamp(current.rgb + i.specular.rgb, float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0)), current.a);
    }
    if ((bits & F_ALPHATEST) != 0u) {
        float a8 = floor(current.a * 255.0 + 0.5);
        if (!ff_compare(u.flags.y, a8, u.alpha_fog.x)) {
            discard;
        }
    }
    if ((bits & F_FOG) != 0u) {
        float f = 1.0;
        uint mode = u.flags.z;
        float d = abs(i.fog_depth.y);
        if (mode == 0u) {
            f = i.fog_depth.x;
        } else if (mode == 1u) {
            f = exp(-u.alpha_fog.w * d);
        } else if (mode == 2u) {
            f = exp(-(u.alpha_fog.w * d) * (u.alpha_fog.w * d));
        } else {
            f = (u.alpha_fog.z - d) / max(u.alpha_fog.z - u.alpha_fog.y, 1e-6);
        }
        f = clamp(f, 0.0, 1.0);
        current = float4(lerp(u.fog_color.rgb, current.rgb, f), current.a);
    }
    return current;
}
