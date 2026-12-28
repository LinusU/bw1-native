// SDL_gpu device, fixed-function pipelines and the per-frame command list. See gpu.h.
#include "headless.h"
#include "frame_replay.h"
#include "gpu.h"
#ifdef BW1_UNREAL_BRIDGE
#include "bridge.h"
#endif

#include "immortal.h"
#include "platform.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "../shaders/ff_uniforms.h"
#include "../shaders/generated/ff_shaders.h"

// The user32 module provides the game window. Until it does, a fallback window is created here.
// Delete the fallback (BW1_GPU_FALLBACK_WINDOW) once MainSDLWindow() always returns the real window.
#define BW1_GPU_FALLBACK_WINDOW 1
namespace bw1
{
SDL_Window* MainSDLWindow() __attribute__((weak));
}

namespace bw1::gpu
{

namespace
{

Immortal<std::recursive_mutex> g_mutexStorage; // immortal, see immortal.h
std::recursive_mutex& g_mutex = g_mutexStorage.get();

const SDL_GPUTextureFormat kColorFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
const SDL_GPUTextureFormat kDepthFormat = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;

struct Cmd
{
	enum Type : uint8_t
	{
		UPLOAD,
		DRAW,
		CLEAR,
		PRESENT
	} type = DRAW;
	SDL_GPUTexture* target = nullptr;
	SDL_GPUTexture* depth = nullptr;
	// UPLOAD
	uint32_t data_off = 0;
	int x = 0, y = 0, w = 0, h = 0;
	// CLEAR
	bool clear_color = false, clear_depth = false;
	float color[4] = {0, 0, 0, 0};
	float z = 1.0f;
	// DRAW
	PipeKey pipe;
	uint32_t uni_idx = 0;
	uint32_t idx_first = 0;
	uint32_t count = 0;
	int32_t vtx_base = 0;
	bool indexed = false;
	SDL_GPUTexture* tex[2] = {nullptr, nullptr};
	SamplerKey samp[2];
	Viewport vp;
	int scissor[4] = {0, 0, 0, 0};
	// PRESENT: tex is `target`, source region below
	int tex_w = 0, tex_h = 0, sx = 0, sy = 0, sw = 0, sh = 0;
};

struct TexInfo
{
	int w = 0, h = 0;
};

// Commands, and what they draw.
struct Stream
{
	std::vector<Cmd> cmds;
	std::vector<Vertex> verts;
	std::vector<uint32_t> idx;
	std::vector<FFUniforms> uniforms;

	void Clear()
	{
		cmds.clear();
		verts.clear();
		idx.clear();
		uniforms.clear();
	}
};

// The drawing of a picture that nobody may ever look at.
struct Later
{
	SDL_GPUTexture* target = nullptr;
	bool presented = false; // The next command is of another picture.
	Stream stream;
};

struct State : Stream
{
	bool init_tried = false;
	bool ok = false;
	SDL_GPUDevice* device = nullptr;
	SDL_Window* window = nullptr;
	SDL_GPUShader* vs = nullptr;
	SDL_GPUShader* fs = nullptr;
	SDL_GPUTextureFormat swap_format = SDL_GPU_TEXTUREFORMAT_INVALID;
	SDL_GPUTexture* offscreen = nullptr; // headless present target
	int offscreen_w = 0, offscreen_h = 0;
	std::unordered_map<uint64_t, SDL_GPUGraphicsPipeline*> pipelines;
	std::unordered_map<uint32_t, SDL_GPUSampler*> samplers;
	SDL_GPUTexture* white = nullptr;

	std::vector<uint8_t> upload_data;
	std::vector<SDL_GPUTexture*> retire;
	// While `lazy`, what draws into the textures that get presented waits here until something reads
	// them. The oldest comes first.
	bool lazy = false;
	std::unordered_set<SDL_GPUTexture*> screens;
	std::vector<Later> later;
	std::unordered_set<SDL_GPUTexture*> fresh;
	std::unordered_map<SDL_GPUTexture*, TexInfo> info;

	SDL_GPUTransferBuffer* upload_tb = nullptr;
	uint32_t upload_tb_size = 0;
	SDL_GPUBuffer* vbuf = nullptr;
	uint32_t vbuf_size = 0;
	SDL_GPUBuffer* ibuf = nullptr;
	uint32_t ibuf_size = 0;

	PresentInfo last_present;
	std::string shot_path; // set by SaveNextPresent
	Stats stats;
	Uint64 last_log = 0;
	bool log = false;
};

State S;

void Log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void Log(const char* fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fputs("[gfx] ", stderr);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
}

SDL_GPUShader* MakeShader(SDL_GPUShaderFormat avail, bool vertex)
{
	SDL_GPUShaderCreateInfo info = {};
	info.stage = vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
	info.num_samplers = vertex ? 0 : 2;
	info.num_uniform_buffers = 1;
	if (avail & SDL_GPU_SHADERFORMAT_MSL)
	{
		info.format = SDL_GPU_SHADERFORMAT_MSL;
		info.code = vertex ? ff_vert_msl : ff_frag_msl;
		info.code_size = vertex ? ff_vert_msl_size : ff_frag_msl_size;
		info.entrypoint = vertex ? ff_vert_msl_entry : ff_frag_msl_entry;
	}
	else if (avail & SDL_GPU_SHADERFORMAT_SPIRV)
	{
		info.format = SDL_GPU_SHADERFORMAT_SPIRV;
		info.code = vertex ? ff_vert_spv : ff_frag_spv;
		info.code_size = vertex ? ff_vert_spv_size : ff_frag_spv_size;
		info.entrypoint = vertex ? ff_vert_spv_entry : ff_frag_spv_entry;
	}
	else
	{
		info.format = SDL_GPU_SHADERFORMAT_DXIL;
		info.code = vertex ? ff_vert_dxil : ff_frag_dxil;
		info.code_size = vertex ? ff_vert_dxil_size : ff_frag_dxil_size;
		info.entrypoint = vertex ? ff_vert_dxil_entry : ff_frag_dxil_entry;
	}
	return SDL_CreateGPUShader(S.device, &info);
}

SDL_GPUBlendFactor BlendFactor(int f, bool alpha)
{
	switch (f)
	{
	case 1: return SDL_GPU_BLENDFACTOR_ZERO;
	case 2: return SDL_GPU_BLENDFACTOR_ONE;
	case 3: return alpha ? SDL_GPU_BLENDFACTOR_SRC_ALPHA : SDL_GPU_BLENDFACTOR_SRC_COLOR;
	case 4: return alpha ? SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA : SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR;
	case 5: return SDL_GPU_BLENDFACTOR_SRC_ALPHA;
	case 6: return SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
	case 7: return SDL_GPU_BLENDFACTOR_DST_ALPHA;
	case 8: return SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA;
	case 9: return alpha ? SDL_GPU_BLENDFACTOR_DST_ALPHA : SDL_GPU_BLENDFACTOR_DST_COLOR;
	case 10: return alpha ? SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA : SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_COLOR;
	case 11: return SDL_GPU_BLENDFACTOR_SRC_ALPHA_SATURATE;
	default: return SDL_GPU_BLENDFACTOR_ONE;
	}
}

SDL_GPUCompareOp Compare(int f)
{
	switch (f)
	{
	case 1: return SDL_GPU_COMPAREOP_NEVER;
	case 2: return SDL_GPU_COMPAREOP_LESS;
	case 3: return SDL_GPU_COMPAREOP_EQUAL;
	case 4: return SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
	case 5: return SDL_GPU_COMPAREOP_GREATER;
	case 6: return SDL_GPU_COMPAREOP_NOT_EQUAL;
	case 7: return SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
	default: return SDL_GPU_COMPAREOP_ALWAYS;
	}
}

SDL_GPUSamplerAddressMode Address(int a)
{
	switch (a)
	{
	case 2: return SDL_GPU_SAMPLERADDRESSMODE_MIRRORED_REPEAT;
	case 3:
	case 4: return SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
	default: return SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
	}
}

SDL_GPUGraphicsPipeline* GetPipeline(const PipeKey& k)
{
	uint64_t key = k.Pack();
	auto it = S.pipelines.find(key);
	if (it != S.pipelines.end())
		return it->second;

	SDL_GPUVertexBufferDescription vb = {};
	vb.slot = 0;
	vb.pitch = sizeof(Vertex);
	vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
	SDL_GPUVertexAttribute attrs[6] = {};
	attrs[0] = {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, (Uint32)offsetof(Vertex, pos)};
	attrs[1] = {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, (Uint32)offsetof(Vertex, normal)};
	attrs[2] = {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, (Uint32)offsetof(Vertex, diffuse)};
	attrs[3] = {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, (Uint32)offsetof(Vertex, specular)};
	attrs[4] = {4, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, (Uint32)offsetof(Vertex, uv0)};
	attrs[5] = {5, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, (Uint32)offsetof(Vertex, uv1)};

	SDL_GPUColorTargetDescription ct = {};
	ct.format = k.swapchain_target ? S.swap_format : kColorFormat;
	if (k.blend)
	{
		int src = k.src, dst = k.dst;
		if (src == 12) // BOTHSRCALPHA
		{
			src = 5;
			dst = 6;
		}
		else if (src == 13) // BOTHINVSRCALPHA
		{
			src = 6;
			dst = 5;
		}
		ct.blend_state.enable_blend = true;
		ct.blend_state.src_color_blendfactor = BlendFactor(src, false);
		ct.blend_state.dst_color_blendfactor = BlendFactor(dst, false);
		ct.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
		ct.blend_state.src_alpha_blendfactor = BlendFactor(src, true);
		ct.blend_state.dst_alpha_blendfactor = BlendFactor(dst, true);
		ct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
	}
	if (!k.color_write)
	{
		ct.blend_state.enable_color_write_mask = true;
		ct.blend_state.color_write_mask = 0;
	}

	SDL_GPUGraphicsPipelineCreateInfo info = {};
	info.vertex_shader = S.vs;
	info.fragment_shader = S.fs;
	info.vertex_input_state.vertex_buffer_descriptions = &vb;
	info.vertex_input_state.num_vertex_buffers = 1;
	info.vertex_input_state.vertex_attributes = attrs;
	info.vertex_input_state.num_vertex_attributes = 6;
	switch (k.topology)
	{
	case TOPO_POINTS: info.primitive_type = SDL_GPU_PRIMITIVETYPE_POINTLIST; break;
	case TOPO_LINES: info.primitive_type = SDL_GPU_PRIMITIVETYPE_LINELIST; break;
	case TOPO_LINESTRIP: info.primitive_type = SDL_GPU_PRIMITIVETYPE_LINESTRIP; break;
	case TOPO_TRISTRIP: info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP; break;
	default: info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST; break;
	}
	info.rasterizer_state.fill_mode = k.wire ? SDL_GPU_FILLMODE_LINE : SDL_GPU_FILLMODE_FILL;
	switch (k.cull)
	{
	case 2: info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_FRONT; break; // D3DCULL_CW culls clockwise faces
	case 3: info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_BACK; break;  // D3DCULL_CCW
	default: info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE; break;
	}
	// D3D front faces are clockwise on the (y-down) screen.
	info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_CLOCKWISE;
	info.rasterizer_state.enable_depth_clip = true;
	if (k.zbias != 0)
	{
		info.rasterizer_state.enable_depth_bias = true;
		info.rasterizer_state.depth_bias_constant_factor = -(float)k.zbias * 16.0f;
	}
	info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
	if (k.has_depth)
	{
		info.depth_stencil_state.enable_depth_test = k.depth_test != 0;
		info.depth_stencil_state.enable_depth_write = k.depth_test && k.depth_write;
		info.depth_stencil_state.compare_op = Compare(k.depth_func);
		info.target_info.has_depth_stencil_target = true;
		info.target_info.depth_stencil_format = kDepthFormat;
	}
	info.target_info.color_target_descriptions = &ct;
	info.target_info.num_color_targets = 1;

	SDL_GPUGraphicsPipeline* p = SDL_CreateGPUGraphicsPipeline(S.device, &info);
	if (!p)
		Log("pipeline creation failed: %s", SDL_GetError());
	S.stats.pipelines++;
	S.pipelines[key] = p;
	return p;
}

SDL_GPUSampler* GetSampler(const SamplerKey& k)
{
	uint32_t key = k.Pack();
	auto it = S.samplers.find(key);
	if (it != S.samplers.end())
		return it->second;
	SDL_GPUSamplerCreateInfo info = {};
	info.mag_filter = k.mag >= 2 ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
	info.min_filter = k.min >= 2 ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
	info.mipmap_mode = k.mip >= 3 ? SDL_GPU_SAMPLERMIPMAPMODE_LINEAR : SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
	info.address_mode_u = Address(k.addr_u);
	info.address_mode_v = Address(k.addr_v);
	info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
	info.min_lod = 0;
	info.max_lod = 0; // textures have a single level
	SDL_GPUSampler* s = SDL_CreateGPUSampler(S.device, &info);
	S.samplers[key] = s;
	return s;
}

SDL_GPUTexture* MakeTexture(int w, int h, SDL_GPUTextureFormat fmt, SDL_GPUTextureUsageFlags usage)
{
	SDL_GPUTextureCreateInfo info = {};
	info.type = SDL_GPU_TEXTURETYPE_2D;
	info.format = fmt;
	info.usage = usage;
	info.width = (Uint32)std::max(w, 1);
	info.height = (Uint32)std::max(h, 1);
	info.layer_count_or_depth = 1;
	info.num_levels = 1;
	info.sample_count = SDL_GPU_SAMPLECOUNT_1;
	SDL_GPUTexture* t = SDL_CreateGPUTexture(S.device, &info);
	if (!t)
	{
		Log("texture %dx%d creation failed: %s", w, h, SDL_GetError());
		return nullptr;
	}
	S.info[t] = {w, h};
	S.fresh.insert(t);
	return t;
}

uint32_t AlignUp(uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); }

void FreeRetired()
{
	if (S.retire.empty())
		return;
	std::unordered_set<SDL_GPUTexture*> named;
	for (auto& later : S.later)
		for (auto& c : later.stream.cmds)
			named.insert({c.depth, c.tex[0], c.tex[1]});
	std::vector<SDL_GPUTexture*> kept;
	for (SDL_GPUTexture* t : S.retire)
	{
		if (named.count(t))
		{
			kept.push_back(t);
			continue;
		}
		S.fresh.erase(t);
		S.info.erase(t);
		SDL_ReleaseGPUTexture(S.device, t);
	}
	S.retire.swap(kept);
}

void LogStats()
{
	if (!S.log)
		return;
	Uint64 now = SDL_GetTicks();
	if (now - S.last_log > 1000)
	{
		S.last_log = now;
		Log("draws %u uploads %u (%u KB) readbacks %u flushes %u presents %u pipelines %u performed %u",
		    S.stats.draws, S.stats.uploads, S.stats.upload_bytes >> 10, S.stats.readbacks, S.stats.flushes,
		    S.stats.presents, S.stats.pipelines, S.stats.performed);
		S.stats = {};
	}
}

// Draws what waits for something to read `target`.
void Perform(SDL_GPUTexture* target)
{
	auto it = std::find_if(S.later.begin(), S.later.end(), [&](auto& later) { return later.target == target; });
	if (it == S.later.end())
		return;
	Stream stream = std::move(it->stream);
	S.later.erase(it);
	Flush(false);
	std::swap(static_cast<Stream&>(S), stream);
	Flush(false);
	S.stats.performed++;
}

// Where the commands for `target` go.
Stream& Into(SDL_GPUTexture* target)
{
	if (!S.lazy)
	{
		// A picture may show parts of the ones before it.
		while (!S.later.empty())
			Perform(S.later.front().target);
		return S;
	}
	if (!S.screens.count(target))
		return S;
	auto it = std::find_if(S.later.begin(), S.later.end(), [&](auto& later) { return later.target == target; });
	if (it == S.later.end())
	{
		S.later.push_back({target});
	}
	else if (it->presented)
	{
		it->stream.Clear();
		it->presented = false;
		std::rotate(it, it + 1, S.later.end());
	}
	else
	{
		return it->stream;
	}
	return S.later.back().stream;
}

} // namespace

uint64_t PipeKey::Pack() const
{
	uint64_t v = 0;
	auto put = [&](uint64_t x, int bits) { v = (v << bits) | (x & ((1ull << bits) - 1)); };
	put(topology, 3);
	put(blend, 1);
	put(src, 4);
	put(dst, 4);
	put(depth_test, 1);
	put(depth_func, 4);
	put(depth_write, 1);
	put(cull, 2);
	put(wire, 1);
	put(color_write, 1);
	put(has_depth, 1);
	put(swapchain_target, 1);
	put((uint8_t)zbias, 8);
	return v;
}

Guard::Guard() { g_mutex.lock(); }
Guard::~Guard() { g_mutex.unlock(); }

bool IsInitialized() { return S.ok; }
bool Lazy() { return S.lazy; }
SDL_GPUDevice* Device() { return S.device; }
Stats& GetStats() { return S.stats; }
static Immortal<std::mutex> g_present_mutexStorage; // immortal, see immortal.h
static std::mutex& g_present_mutex = g_present_mutexStorage.get();
// (the UI thread reads the mapping while a render thread presents)
PresentInfo LastPresent()
{
	std::lock_guard<std::mutex> lock(g_present_mutex);
	return S.last_present;
}

bool WindowToGame(float wx, float wy, float* gx, float* gy)
{
	PresentInfo p = LastPresent();
	if (p.w <= 0 || p.h <= 0 || p.src_w <= 0 || p.src_h <= 0 || p.win_w <= 0 || p.win_h <= 0)
		return false;
	float px = wx * p.pix_w / p.win_w, py = wy * p.pix_h / p.win_h;
	*gx = (px - p.x) * p.src_w / p.w;
	*gy = (py - p.y) * p.src_h / p.h;
	return true;
}

bool GameToWindow(float gx, float gy, float* wx, float* wy)
{
	PresentInfo p = LastPresent();
	if (p.w <= 0 || p.h <= 0 || p.src_w <= 0 || p.src_h <= 0 || p.pix_w <= 0 || p.pix_h <= 0)
		return false;
	*wx = (p.x + gx * p.w / p.src_w) * p.win_w / p.pix_w;
	*wy = (p.y + gy * p.h / p.src_h) * p.win_h / p.pix_h;
	return true;
}

void WindowToGameScale(float* sx, float* sy)
{
	PresentInfo p = LastPresent();
	*sx = *sy = 1;
	if (p.w <= 0 || p.h <= 0 || p.src_w <= 0 || p.src_h <= 0 || p.win_w <= 0 || p.win_h <= 0)
		return;
	*sx = (float)p.pix_w / p.win_w * p.src_w / p.w;
	*sy = (float)p.pix_h / p.win_h * p.src_h / p.h;
}

bool Init()
{
	Guard g;
	if (S.init_tried)
		return S.ok;
	S.init_tried = true;
	S.log = getenv("BW1_GFX_LOG") != nullptr;

	if (!SDL_WasInit(SDL_INIT_VIDEO) && !SDL_InitSubSystem(SDL_INIT_VIDEO))
	{
		Log("SDL video init failed: %s", SDL_GetError());
		return false;
	}
	SDL_Window* window = bw1::MainSDLWindow ? bw1::MainSDLWindow() : nullptr;
#if BW1_GPU_FALLBACK_WINDOW
	if (!window)
	{
		window = SDL_CreateWindow("Black & White", 640, 480, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
		if (!window)
		{
			Log("fallback window creation failed: %s", SDL_GetError());
			return false;
		}
		Log("MainSDLWindow() is not available; using a fallback window");
	}
#endif
	if (!window)
	{
		Log("no window to render to");
		return false;
	}
	S.window = window;

	SDL_GPUShaderFormat formats = SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL | SDL_GPU_SHADERFORMAT_DXIL;
	S.device = SDL_CreateGPUDevice(formats, getenv("BW1_GPU_DEBUG") != nullptr, nullptr);
	if (!S.device)
	{
		Log("SDL_CreateGPUDevice failed: %s", SDL_GetError());
		return false;
	}
	if (bw1::Headless())
	{
		S.swap_format = kColorFormat;
	}
	else
	{
		if (!SDL_ClaimWindowForGPUDevice(S.device, window))
		{
			Log("SDL_ClaimWindowForGPUDevice failed: %s", SDL_GetError());
			return false;
		}
		S.swap_format = SDL_GetGPUSwapchainTextureFormat(S.device, window);
	}
	SDL_GPUShaderFormat avail = SDL_GetGPUShaderFormats(S.device);
	S.vs = MakeShader(avail, true);
	S.fs = MakeShader(avail, false);
	if (!S.vs || !S.fs)
	{
		Log("shader creation failed: %s", SDL_GetError());
		return false;
	}
	Log("driver %s", SDL_GetGPUDeviceDriver(S.device));

	S.white = MakeTexture(1, 1, kColorFormat, SDL_GPU_TEXTUREUSAGE_SAMPLER);
	if (S.white)
	{
		const uint8_t px[4] = {255, 255, 255, 255};
		S.fresh.erase(S.white);
		CmdUpload(S.white, 0, 0, 1, 1, px);
	}
	S.ok = true;
	return true;
}

SDL_GPUTexture* WhiteTexture() { return S.white; }

SDL_GPUTexture* CreateColorTexture(int w, int h, bool render_target)
{
	Guard g;
	if (!Init())
		return nullptr;
	SDL_GPUTextureUsageFlags usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
	if (render_target)
		usage |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
	return MakeTexture(w, h, kColorFormat, usage);
}

SDL_GPUTexture* CreateDepthTexture(int w, int h)
{
	Guard g;
	if (!Init())
		return nullptr;
	return MakeTexture(w, h, kDepthFormat, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET);
}

void DestroyTexture(SDL_GPUTexture* tex)
{
	Guard g;
	if (!tex || !S.ok)
		return;
	S.screens.erase(tex);
	std::erase_if(S.later, [&](auto& later) { return later.target == tex; });
	// Recorded commands may still name it: release after the next flush.
	S.retire.push_back(tex);
}

void CmdUpload(SDL_GPUTexture* tex, int x, int y, int w, int h, const uint8_t* rgba)
{
	Guard g;
	if (!tex || w <= 0 || h <= 0)
		return;
	Perform(tex);
	Cmd c;
	c.type = Cmd::UPLOAD;
	c.target = tex;
	c.x = x;
	c.y = y;
	c.w = w;
	c.h = h;
	size_t bytes = (size_t)w * h * 4;
	c.data_off = (uint32_t)AlignUp((uint32_t)S.upload_data.size(), 16);
	S.upload_data.resize(c.data_off + bytes);
	memcpy(S.upload_data.data() + c.data_off, rgba, bytes);
	S.fresh.erase(tex);
	S.cmds.push_back(c);
	S.stats.uploads++;
	S.stats.upload_bytes += (uint32_t)bytes;
	// Keep the per-frame arena bounded.
	if (S.upload_data.size() > (256u << 20))
		Flush(false);
}

void CmdClear(SDL_GPUTexture* target, SDL_GPUTexture* depth, bool clear_color, const float color[4], bool clear_depth,
              float z)
{
	Guard g;
	if (!S.ok || (!clear_color && !clear_depth))
		return;
	Cmd c;
	c.type = Cmd::CLEAR;
	c.target = target;
	c.depth = depth;
	c.clear_color = clear_color && target;
	c.clear_depth = clear_depth && depth;
	if (clear_color)
		memcpy(c.color, color, sizeof(c.color));
	c.z = z;
	Into(target).cmds.push_back(c);
}

void CmdDraw(const DrawDesc& d, const Vertex* vertices, uint32_t vertex_count, const uint32_t* indices,
             uint32_t index_count)
{
	Guard g;
	if (!S.ok || !d.target || vertex_count == 0)
		return;
	for (auto* tex : d.tex)
		if (tex != d.target)
			Perform(tex);
	auto& s = Into(d.target);
	Cmd c;
	c.type = Cmd::DRAW;
	c.target = d.target;
	c.depth = d.depth;
	c.pipe = d.pipe;
	c.pipe.has_depth = d.depth != nullptr;
	c.vtx_base = (int32_t)s.verts.size();
	s.verts.insert(s.verts.end(), vertices, vertices + vertex_count);
	if (indices)
	{
		c.indexed = true;
		c.idx_first = (uint32_t)s.idx.size();
		c.count = index_count;
		s.idx.insert(s.idx.end(), indices, indices + index_count);
	}
	else
	{
		c.count = vertex_count;
	}
	s.uniforms.push_back(*d.uniforms);
	c.uni_idx = (uint32_t)s.uniforms.size() - 1;
	for (int i = 0; i < 2; i++)
	{
		c.tex[i] = d.tex[i];
		c.samp[i] = d.sampler[i];
	}
	c.vp = d.viewport;
	memcpy(c.scissor, d.scissor, sizeof(c.scissor));
	s.cmds.push_back(c);
	S.stats.draws++;
	if (s.verts.size() > 8u * 1000 * 1000)
	{
		Perform(d.target);
		Flush(false);
	}
}

void SaveNextPresent(const char* path)
{
	Guard g;
	S.shot_path = path;
}

namespace
{
void SavePresented(SDL_GPUTexture* tex, int tex_w, int tex_h, int src_x, int src_y, int src_w, int src_h)
{
	std::string path;
	path.swap(S.shot_path);
	std::vector<uint8_t> pixels((size_t)tex_w * tex_h * 4);
	if (!Download(tex, tex_w, tex_h, pixels.data()))
	{
		Log("screenshot %s: readback failed", path.c_str());
		return;
	}
	SDL_Surface* full = SDL_CreateSurfaceFrom(tex_w, tex_h, SDL_PIXELFORMAT_RGBA32, pixels.data(), tex_w * 4);
	// RGBX: the back buffer's alpha is not meaningful and must not make the PNG transparent.
	SDL_Surface* out = src_w > 0 && src_h > 0 ? SDL_CreateSurface(src_w, src_h, SDL_PIXELFORMAT_RGBX32) : nullptr;
	SDL_Rect crop = {src_x, src_y, src_w, src_h};
	// Copy RGB as is: the back buffer's alpha channel (left over from blending) must not fade the PNG.
	if (full)
		SDL_SetSurfaceBlendMode(full, SDL_BLENDMODE_NONE);
	bool ok = full && out && SDL_BlitSurface(full, &crop, out, nullptr) && SDL_SavePNG(out, path.c_str());
	Log("screenshot %s: %s", path.c_str(), ok ? "saved" : SDL_GetError());
	SDL_DestroySurface(out);
	SDL_DestroySurface(full);
}

void WindowSize(int* w, int* h)
{
	SDL_GetWindowSize(S.window, w, h);
	if (*w <= 0 || *h <= 0)
	{
		*w = 800;
		*h = 600;
	}
}

// Where the picture of a present goes in a target of that size.
void Letterbox(Cmd& present, Uint32 swap_w, Uint32 swap_h)
{
	if (present.sw <= 0 || present.sh <= 0)
		return;
	float scale = std::min((float)swap_w / present.sw, (float)swap_h / present.sh);
	float dw = present.sw * scale, dh = present.sh * scale;
	float dx = ((float)swap_w - dw) * 0.5f, dy = ((float)swap_h - dh) * 0.5f;
	int win_w = 0, win_h = 0;
	SDL_GetWindowSize(S.window, &win_w, &win_h);
	std::lock_guard<std::mutex> lock(g_present_mutex);
	S.last_present = {dx, dy, dw, dh, present.sw, present.sh, win_w, win_h, (int)swap_w, (int)swap_h};
	present.x = (int)dx;
	present.y = (int)dy;
	present.w = (int)dw;
	present.h = (int)dh;
}
} // namespace

void CmdPresent(SDL_GPUTexture* tex, int tex_w, int tex_h, int src_x, int src_y, int src_w, int src_h)
{
	Guard g;
	if (!S.ok)
		return;
	Cmd c;
	c.type = Cmd::PRESENT;
	c.target = tex;
	c.tex_w = tex_w;
	c.tex_h = tex_h;
	c.sx = src_x;
	c.sy = src_y;
	c.sw = src_w;
	c.sh = src_h;
#ifdef BW1_UNREAL_BRIDGE
	if (bridge::Launched())
	{
		// There is no window to show it in.
		int ww = 0, wh = 0;
		WindowSize(&ww, &wh);
		Letterbox(c, ww, wh);
		Flush(false);
		S.stats.presents++;
		LogStats();
		S.screens.insert(tex);
		for (auto& later : S.later)
			if (later.target == tex)
				later.presented = true;
		bridge::Present(tex, tex_w, tex_h, src_x, src_y, src_w, src_h);
		S.lazy = !bridge::Watched();
		return;
	}
#endif
	S.cmds.push_back(c);
	Flush(false);
	S.stats.presents++;
	auto* replay = FrameReplay::Get();
	if (replay)
		S.shot_path = replay->CapturePath();
	if (!S.shot_path.empty())
		SavePresented(tex, tex_w, tex_h, src_x, src_y, src_w, src_h);
	if (replay)
		replay->Presented();
}

namespace
{

// Executes the recorded commands on one command buffer.
struct Executor
{
	SDL_GPUCommandBuffer* cb = nullptr;
	SDL_GPURenderPass* rp = nullptr;
	SDL_GPUCopyPass* cp = nullptr;
	SDL_GPUTexture* rp_target = nullptr;
	SDL_GPUTexture* rp_depth = nullptr;
	SDL_GPUTransferBuffer* tb = nullptr;
	uint32_t vtx_off = 0, idx_off = 0;
	SDL_GPUGraphicsPipeline* bound = nullptr;
	bool vb_bound = false;

	void EndRender()
	{
		if (rp)
		{
			SDL_EndGPURenderPass(rp);
			rp = nullptr;
			rp_target = rp_depth = nullptr;
			bound = nullptr;
			vb_bound = false;
		}
	}
	void EndCopy()
	{
		if (cp)
		{
			SDL_EndGPUCopyPass(cp);
			cp = nullptr;
		}
	}
	void BeginRender(SDL_GPUTexture* target, SDL_GPUTexture* depth, bool clear_color, const float* color,
	                 bool clear_depth, float z)
	{
		EndRender();
		EndCopy();
		SDL_GPUColorTargetInfo ci = {};
		ci.texture = target;
		ci.store_op = SDL_GPU_STOREOP_STORE;
		if (clear_color || S.fresh.count(target))
		{
			ci.load_op = SDL_GPU_LOADOP_CLEAR;
			if (clear_color)
				ci.clear_color = {color[0], color[1], color[2], color[3]};
		}
		else
		{
			ci.load_op = SDL_GPU_LOADOP_LOAD;
		}
		S.fresh.erase(target);
		SDL_GPUDepthStencilTargetInfo di = {};
		if (depth)
		{
			di.texture = depth;
			di.store_op = SDL_GPU_STOREOP_STORE;
			di.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
			di.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
			if (clear_depth || S.fresh.count(depth))
			{
				di.load_op = SDL_GPU_LOADOP_CLEAR;
				di.clear_depth = clear_depth ? z : 1.0f;
			}
			else
			{
				di.load_op = SDL_GPU_LOADOP_LOAD;
			}
			S.fresh.erase(depth);
		}
		rp = SDL_BeginGPURenderPass(cb, &ci, 1, depth ? &di : nullptr);
		rp_target = target;
		rp_depth = depth;
	}
};

} // namespace

void Flush(bool wait)
{
	Guard g;
	if (!S.ok)
	{
		S.cmds.clear();
		S.upload_data.clear();
		S.verts.clear();
		S.idx.clear();
		S.uniforms.clear();
		return;
	}
	if (S.cmds.empty())
	{
		FreeRetired();
		return;
	}
	S.stats.flushes++;

	Executor ex;
	ex.cb = SDL_AcquireGPUCommandBuffer(S.device);
	if (!ex.cb)
	{
		Log("SDL_AcquireGPUCommandBuffer failed: %s", SDL_GetError());
		S.cmds.clear();
		return;
	}

	// A present is always last: it needs the swapchain to size its quad.
	SDL_GPUTexture* swap = nullptr;
	Uint32 swap_w = 0, swap_h = 0;
	Cmd present;
	bool has_present = S.cmds.back().type == Cmd::PRESENT;
	uint32_t present_vtx_base = 0, present_uni = 0;
	if (has_present)
	{
		present = S.cmds.back();
		S.cmds.pop_back();
		if (bw1::Headless())
		{
			// No swapchain: present into an offscreen texture the size the window would have.
			int ww = 0, wh = 0;
			WindowSize(&ww, &wh);
			if (!S.offscreen || S.offscreen_w != ww || S.offscreen_h != wh)
			{
				if (S.offscreen)
					SDL_ReleaseGPUTexture(S.device, S.offscreen);
				S.offscreen = MakeTexture(ww, wh, S.swap_format,
				                          SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
				S.offscreen_w = ww;
				S.offscreen_h = wh;
			}
			swap = S.offscreen;
			swap_w = (Uint32)ww;
			swap_h = (Uint32)wh;
		}
		else if (!SDL_WaitAndAcquireGPUSwapchainTexture(ex.cb, S.window, &swap, &swap_w, &swap_h))
		{
			Log("swapchain acquire failed: %s", SDL_GetError());
			swap = nullptr;
		}
		if (swap && present.sw > 0 && present.sh > 0)
		{
			Letterbox(present, swap_w, swap_h);
			auto [dx, dy, dw, dh] = std::array{S.last_present.x, S.last_present.y, S.last_present.w, S.last_present.h};
			// Quad in the letterboxed viewport; the shader's rt is the viewport size.
			float u0 = (float)present.sx / present.tex_w, u1 = (float)(present.sx + present.sw) / present.tex_w;
			float v0 = (float)present.sy / present.tex_h, v1 = (float)(present.sy + present.sh) / present.tex_h;
			float x0 = -0.5f, y0 = -0.5f, x1 = dw - 0.5f, y1 = dh - 0.5f;
			Vertex q[4] = {};
			float xs[4] = {x0, x1, x0, x1}, ys[4] = {y0, y0, y1, y1};
			float us[4] = {u0, u1, u0, u1}, vs[4] = {v0, v0, v1, v1};
			for (int i = 0; i < 4; i++)
			{
				q[i].pos[0] = xs[i];
				q[i].pos[1] = ys[i];
				q[i].pos[2] = 0;
				q[i].pos[3] = 1;
				memset(q[i].diffuse, 255, 4);
				q[i].uv0[0] = us[i];
				q[i].uv0[1] = vs[i];
			}
			present_vtx_base = (uint32_t)S.verts.size();
			S.verts.insert(S.verts.end(), q, q + 4);
			FFUniforms u = {};
			u.rt[0] = dw;
			u.rt[1] = dh;
			u.rt[2] = dw;
			u.rt[3] = dh;
			u.flags[0] = FF_PRETRANSFORMED | FF_HAS_DIFFUSE;
			u.flags[1] = 8;
			u.alpha_fog[0] = 0;
			u.tfactor[0] = u.tfactor[1] = u.tfactor[2] = u.tfactor[3] = 1;
			for (int i = 0; i < 16; i += 5)
			{
				u.world[i] = u.view[i] = u.proj[i] = u.normal_mat[i] = 1;
				u.stages[0].texmat[i] = u.stages[1].texmat[i] = 1;
			}
			u.stages[0].ops[0] = 2; // SELECTARG1
			u.stages[0].ops[1] = 2; // texture
			u.stages[0].ops[3] = 2;
			u.stages[0].ops2[0] = 2;
			u.stages[0].ops2[3] = 1;
			u.stages[1].ops[0] = 1;
			present_uni = (uint32_t)S.uniforms.size();
			S.uniforms.push_back(u);
		}
	}

	// Stage everything the GPU needs in one transfer buffer: texture data, vertices, indices.
	uint32_t tex_bytes = (uint32_t)S.upload_data.size();
	uint32_t vtx_bytes = (uint32_t)(S.verts.size() * sizeof(Vertex));
	uint32_t idx_bytes = (uint32_t)(S.idx.size() * sizeof(uint32_t));
	uint32_t vtx_off = AlignUp(tex_bytes, 16);
	uint32_t idx_off = AlignUp(vtx_off + vtx_bytes, 16);
	uint32_t total = idx_off + idx_bytes;
	if (total > S.upload_tb_size)
	{
		if (S.upload_tb)
			SDL_ReleaseGPUTransferBuffer(S.device, S.upload_tb);
		S.upload_tb_size = std::max<uint32_t>(total, S.upload_tb_size * 2);
		SDL_GPUTransferBufferCreateInfo ti = {};
		ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		ti.size = S.upload_tb_size;
		S.upload_tb = SDL_CreateGPUTransferBuffer(S.device, &ti);
	}
	if (vtx_bytes > S.vbuf_size)
	{
		if (S.vbuf)
			SDL_ReleaseGPUBuffer(S.device, S.vbuf);
		S.vbuf_size = std::max<uint32_t>(vtx_bytes, S.vbuf_size * 2);
		SDL_GPUBufferCreateInfo bi = {};
		bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
		bi.size = S.vbuf_size;
		S.vbuf = SDL_CreateGPUBuffer(S.device, &bi);
	}
	if (idx_bytes > S.ibuf_size)
	{
		if (S.ibuf)
			SDL_ReleaseGPUBuffer(S.device, S.ibuf);
		S.ibuf_size = std::max<uint32_t>(idx_bytes, S.ibuf_size * 2);
		SDL_GPUBufferCreateInfo bi = {};
		bi.usage = SDL_GPU_BUFFERUSAGE_INDEX;
		bi.size = S.ibuf_size;
		S.ibuf = SDL_CreateGPUBuffer(S.device, &bi);
	}
	ex.tb = S.upload_tb;
	uint8_t* map = (uint8_t*)SDL_MapGPUTransferBuffer(S.device, S.upload_tb, true);
	if (!map)
	{
		Log("transfer map failed: %s", SDL_GetError());
		SDL_CancelGPUCommandBuffer(ex.cb);
		S.cmds.clear();
		S.upload_data.clear();
		S.verts.clear();
		S.idx.clear();
		S.uniforms.clear();
		return;
	}
	if (tex_bytes)
		memcpy(map, S.upload_data.data(), tex_bytes);
	if (vtx_bytes)
		memcpy(map + vtx_off, S.verts.data(), vtx_bytes);
	if (idx_bytes)
		memcpy(map + idx_off, S.idx.data(), idx_bytes);
	SDL_UnmapGPUTransferBuffer(S.device, S.upload_tb);

	if (vtx_bytes || idx_bytes)
	{
		ex.cp = SDL_BeginGPUCopyPass(ex.cb);
		if (vtx_bytes)
		{
			SDL_GPUTransferBufferLocation src = {S.upload_tb, vtx_off};
			SDL_GPUBufferRegion dst = {S.vbuf, 0, vtx_bytes};
			SDL_UploadToGPUBuffer(ex.cp, &src, &dst, true);
		}
		if (idx_bytes)
		{
			SDL_GPUTransferBufferLocation src = {S.upload_tb, idx_off};
			SDL_GPUBufferRegion dst = {S.ibuf, 0, idx_bytes};
			SDL_UploadToGPUBuffer(ex.cp, &src, &dst, true);
		}
		ex.EndCopy();
	}

	SDL_GPUTexture* tex_for_stage[2];
	for (const Cmd& c : S.cmds)
	{
		switch (c.type)
		{
		case Cmd::UPLOAD: {
			ex.EndRender();
			if (!ex.cp)
				ex.cp = SDL_BeginGPUCopyPass(ex.cb);
			SDL_GPUTextureTransferInfo src = {};
			src.transfer_buffer = S.upload_tb;
			src.offset = c.data_off;
			src.pixels_per_row = c.w;
			src.rows_per_layer = c.h;
			SDL_GPUTextureRegion dst = {};
			dst.texture = c.target;
			dst.x = c.x;
			dst.y = c.y;
			dst.w = c.w;
			dst.h = c.h;
			dst.d = 1;
			SDL_UploadToGPUTexture(ex.cp, &src, &dst, false);
			break;
		}
		case Cmd::CLEAR: {
			ex.BeginRender(c.target ? c.target : ex.rp_target, c.depth, c.clear_color, c.color, c.clear_depth, c.z);
			break;
		}
		case Cmd::DRAW: {
			if (!ex.rp || ex.rp_target != c.target || ex.rp_depth != c.depth)
			{
				ex.EndRender();
				ex.BeginRender(c.target, c.depth, false, nullptr, false, 1.0f);
			}
			SDL_GPUGraphicsPipeline* p = GetPipeline(c.pipe);
			if (!p)
				break;
			if (!ex.vb_bound)
			{
				SDL_GPUBufferBinding vbb = {S.vbuf, 0};
				SDL_BindGPUVertexBuffers(ex.rp, 0, &vbb, 1);
				if (idx_bytes)
				{
					SDL_GPUBufferBinding ibb = {S.ibuf, 0};
					SDL_BindGPUIndexBuffer(ex.rp, &ibb, SDL_GPU_INDEXELEMENTSIZE_32BIT);
				}
				ex.vb_bound = true;
			}
			SDL_BindGPUGraphicsPipeline(ex.rp, p);
			SDL_GPUViewport vp = {c.vp.x, c.vp.y, c.vp.w, c.vp.h, c.vp.min_z, c.vp.max_z};
			SDL_SetGPUViewport(ex.rp, &vp);
			SDL_Rect sc = {c.scissor[0], c.scissor[1], c.scissor[2], c.scissor[3]};
			if (sc.w <= 0 || sc.h <= 0)
				sc = {(int)c.vp.x, (int)c.vp.y, (int)c.vp.w, (int)c.vp.h};
			SDL_SetGPUScissor(ex.rp, &sc);
			const FFUniforms& u = S.uniforms[c.uni_idx];
			SDL_PushGPUVertexUniformData(ex.cb, 0, &u, sizeof(u));
			SDL_PushGPUFragmentUniformData(ex.cb, 0, &u, sizeof(u));
			SDL_GPUTextureSamplerBinding tb[2];
			for (int i = 0; i < 2; i++)
			{
				tb[i].texture = c.tex[i] ? c.tex[i] : S.white;
				tb[i].sampler = GetSampler(c.samp[i]);
			}
			SDL_BindGPUFragmentSamplers(ex.rp, 0, tb, 2);
			if (c.indexed)
				SDL_DrawGPUIndexedPrimitives(ex.rp, c.count, 1, c.idx_first, c.vtx_base, 0);
			else
				SDL_DrawGPUPrimitives(ex.rp, c.count, 1, (Uint32)c.vtx_base, 0);
			break;
		}
		default: break;
		}
	}
	(void)tex_for_stage;
	ex.EndRender();
	ex.EndCopy();

	if (has_present && swap)
	{
		SDL_GPUColorTargetInfo ci = {};
		ci.texture = swap;
		ci.load_op = SDL_GPU_LOADOP_CLEAR;
		ci.store_op = SDL_GPU_STOREOP_STORE;
		ci.clear_color = {0, 0, 0, 1};
		SDL_GPURenderPass* rp = SDL_BeginGPURenderPass(ex.cb, &ci, 1, nullptr);
		if (present.w > 0)
		{
			PipeKey k;
			k.swapchain_target = 1;
			k.topology = TOPO_TRISTRIP; // the present quad is laid out as a strip
			k.cull = 1;
			SDL_GPUGraphicsPipeline* p = GetPipeline(k);
			if (p)
			{
				SDL_GPUBufferBinding vbb = {S.vbuf, 0};
				SDL_BindGPUVertexBuffers(rp, 0, &vbb, 1);
				SDL_BindGPUGraphicsPipeline(rp, p);
				SDL_GPUViewport vp = {(float)present.x, (float)present.y, (float)present.w, (float)present.h, 0, 1};
				SDL_SetGPUViewport(rp, &vp);
				SDL_Rect sc = {present.x, present.y, present.w, present.h};
				SDL_SetGPUScissor(rp, &sc);
				const FFUniforms& u = S.uniforms[present_uni];
				SDL_PushGPUVertexUniformData(ex.cb, 0, &u, sizeof(u));
				SDL_PushGPUFragmentUniformData(ex.cb, 0, &u, sizeof(u));
				SamplerKey sk;
				sk.mag = sk.min = 2;
				sk.addr_u = sk.addr_v = 3;
				SDL_GPUTextureSamplerBinding tb[2] = {{present.target, GetSampler(sk)}, {S.white, GetSampler(sk)}};
				SDL_BindGPUFragmentSamplers(rp, 0, tb, 2);
				SDL_DrawGPUPrimitives(rp, 4, 1, present_vtx_base, 0);
			}
		}
		SDL_EndGPURenderPass(rp);
	}

	if (wait)
	{
		SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(ex.cb);
		if (fence)
		{
			SDL_WaitForGPUFences(S.device, true, &fence, 1);
			SDL_ReleaseGPUFence(S.device, fence);
		}
	}
	else
	{
		SDL_SubmitGPUCommandBuffer(ex.cb);
	}

	S.cmds.clear();
	S.upload_data.clear();
	S.verts.clear();
	S.idx.clear();
	S.uniforms.clear();
	FreeRetired();

	if (has_present)
		LogStats();
}

bool Download(SDL_GPUTexture* tex, int w, int h, uint8_t* out)
{
	return DownloadMapped(tex, w, h, [](const void* data, size_t size, void* user) { memcpy(user, data, size); }, out);
}

struct PendingDownload
{
	SDL_GPUTransferBuffer* tb = nullptr;
	SDL_GPUFence*          fence = nullptr;
	size_t                 size = 0;
};

PendingDownload* DownloadBegin(SDL_GPUTexture* tex, int w, int h)
{
	Guard g;
	if (!S.ok || !tex)
		return nullptr;
	Perform(tex);
	Flush(false);
	S.stats.readbacks++;
	SDL_GPUTransferBufferCreateInfo ti = {};
	ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
	ti.size = (Uint32)(w * h * 4);
	SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(S.device, &ti);
	SDL_GPUCommandBuffer*  cb = SDL_AcquireGPUCommandBuffer(S.device);
	SDL_GPUCopyPass*       cp = SDL_BeginGPUCopyPass(cb);
	SDL_GPUTextureRegion   src = {};
	src.texture = tex;
	src.w = w;
	src.h = h;
	src.d = 1;
	SDL_GPUTextureTransferInfo dst = {};
	dst.transfer_buffer = tb;
	dst.pixels_per_row = w;
	dst.rows_per_layer = h;
	SDL_DownloadFromGPUTexture(cp, &src, &dst);
	SDL_EndGPUCopyPass(cp);
	SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cb);
	if (!fence)
	{
		SDL_ReleaseGPUTransferBuffer(S.device, tb);
		return nullptr;
	}
	return new PendingDownload{tb, fence, (size_t)w * h * 4};
}

int DownloadFinish(PendingDownload* p, bool wait, void (*consume)(const void* data, size_t size, void* user),
                   void* user)
{
	Guard g;
	if (!wait && !SDL_QueryGPUFence(S.device, p->fence))
		return 0;
	SDL_WaitForGPUFences(S.device, true, &p->fence, 1);
	int   result = -1;
	void* m = SDL_MapGPUTransferBuffer(S.device, p->tb, false);
	if (m)
	{
		consume(m, p->size, user);
		SDL_UnmapGPUTransferBuffer(S.device, p->tb);
		result = 1;
	}
	DownloadCancel(p);
	return result;
}

void DownloadCancel(PendingDownload* p)
{
	Guard g;
	if (!p)
		return;
	SDL_WaitForGPUFences(S.device, true, &p->fence, 1);
	SDL_ReleaseGPUFence(S.device, p->fence);
	SDL_ReleaseGPUTransferBuffer(S.device, p->tb);
	delete p;
}

bool DownloadMapped(SDL_GPUTexture* tex, int w, int h, void (*consume)(const void* data, size_t size, void* user),
                    void* user)
{
	PendingDownload* p = DownloadBegin(tex, w, h);
	return p && DownloadFinish(p, true, consume, user) == 1;
}

} // namespace bw1::gpu
