// Internal GPU layer behind the DirectDraw 7 / Direct3D 7 emulation (SDL_gpu).
//
// The DirectDraw side keeps CPU copies of every surface; this layer owns the SDL_GPUDevice, the
// fixed-function pipelines, and a per-frame command list. All GPU work (texture uploads, clears,
// draws, the final present) is recorded in call order and executed by Flush(), so 2D blits and 3D
// draws on the back buffer keep their order.
#pragma once

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <vector>

struct FFUniforms; // 1696-byte uniform block (compat/shaders/ff_uniforms.h)

namespace bw1::gpu
{

// Canonical vertex fed to compat/shaders/ff.hlsl (TEXCOORD0..5). Colors are R,G,B,A byte order.
struct Vertex
{
	float pos[4];
	float normal[3];
	uint8_t diffuse[4];
	uint8_t specular[4];
	float uv0[2];
	float uv1[2];
};
static_assert(sizeof(Vertex) == 52, "vertex layout");

enum Topology : uint8_t
{
	TOPO_POINTS,
	TOPO_LINES,
	TOPO_LINESTRIP,
	TOPO_TRIANGLES,
	TOPO_TRISTRIP,
};

struct PipeKey
{
	uint8_t topology = TOPO_TRIANGLES;
	uint8_t blend = 0; // enable
	uint8_t src = 2;   // D3DBLEND_*
	uint8_t dst = 1;
	uint8_t depth_test = 0;
	uint8_t depth_func = 4; // D3DCMP_*
	uint8_t depth_write = 0;
	uint8_t cull = 1; // D3DCULL_*
	uint8_t wire = 0;
	uint8_t color_write = 1;
	uint8_t has_depth = 0;
	uint8_t swapchain_target = 0;
	int8_t zbias = 0;
	uint64_t Pack() const;
};

struct SamplerKey
{
	uint8_t mag = 1, min = 1, mip = 1; // D3DTFG/D3DTFN/D3DTFP values
	uint8_t addr_u = 1, addr_v = 1;    // D3DTADDRESS_*
	uint32_t Pack() const { return mag | min << 4 | mip << 8 | addr_u << 12 | addr_v << 16; }
};

struct Viewport
{
	float x = 0, y = 0, w = 0, h = 0, min_z = 0, max_z = 1;
};

struct DrawDesc
{
	SDL_GPUTexture* target = nullptr;
	SDL_GPUTexture* depth = nullptr; // may be null
	PipeKey pipe;
	const FFUniforms* uniforms = nullptr; // copied into the command
	SDL_GPUTexture* tex[2] = {nullptr, nullptr};
	SamplerKey sampler[2];
	Viewport viewport;
	int scissor[4] = {0, 0, 0, 0}; // x, y, w, h; w or h == 0 disables the scissor
};

// One recursive lock serializes every DirectDraw/Direct3D entry point (the game draws the mouse cursor
// from another thread).
struct Guard
{
	Guard();
	~Guard();
};

bool Init();
bool IsInitialized();
SDL_GPUDevice* Device();

// Resources. Textures are RGBA8 (color) or D32 (depth); `render_target` adds color-target usage.
SDL_GPUTexture* CreateColorTexture(int w, int h, bool render_target);
SDL_GPUTexture* CreateDepthTexture(int w, int h);
// Safe at any time: the texture outlives commands that were already recorded.
void DestroyTexture(SDL_GPUTexture* tex);
// The 1x1 white texture bound to unused stages.
SDL_GPUTexture* WhiteTexture();

// Recording.
void CmdUpload(SDL_GPUTexture* tex, int x, int y, int w, int h, const uint8_t* rgba); // tight rows, copied
void CmdClear(SDL_GPUTexture* target, SDL_GPUTexture* depth, bool clear_color, const float color[4], bool clear_depth,
              float z);
// `indices` may be null for a non-indexed draw of the vertices in order.
void CmdDraw(const DrawDesc& desc, const Vertex* vertices, uint32_t vertex_count, const uint32_t* indices,
             uint32_t index_count);
// Presents `tex` (w x h region at src_x, src_y) to the window, letterboxed, then flushes.
void CmdPresent(SDL_GPUTexture* tex, int tex_w, int tex_h, int src_x, int src_y, int src_w, int src_h);

// Executes the command list. If `wait` the call returns after the GPU finished.
void Flush(bool wait);
// Whether nobody is going to see this frame, so that the drawing into the presented textures waits until
// something reads them. No depth is drawn meanwhile either.
bool Lazy();
// Flushes, then copies the RGBA8 contents of `tex` into `out` (w*h*4).
bool Download(SDL_GPUTexture* tex, int w, int h, uint8_t* out);
// As Download, but hands the mapped GPU memory (w*h*4 bytes) to `consume` instead of copying it.
bool DownloadMapped(SDL_GPUTexture* tex, int w, int h, void (*consume)(const void* data, size_t size, void* user),
                    void* user);
// Asynchronous form: DownloadBegin flushes and queues the copy without waiting; DownloadFinish hands the data to
// `consume` once the GPU is done (returns 1; 0 if not done yet and !wait, -1 on failure; the download is freed
// unless 0). DownloadCancel frees an unfinished download (it waits for the GPU first).
struct PendingDownload;
PendingDownload* DownloadBegin(SDL_GPUTexture* tex, int w, int h);
int              DownloadFinish(PendingDownload* p, bool wait, void (*consume)(const void* data, size_t size, void* user),
                                void* user);
void             DownloadCancel(PendingDownload* p);

// Saves the frame of the next present (the game-space image, before letterboxing) to `path` as a PNG.
void SaveNextPresent(const char* path);

// Window mapping of the last present: the letterboxed rectangle in swapchain pixels, the source size, and
// the window size in points and the swapchain size in pixels at the time (their ratio is the pixel density).
struct PresentInfo
{
	float x = 0, y = 0, w = 0, h = 0;
	int src_w = 0, src_h = 0;
	int win_w = 0, win_h = 0;
	int pix_w = 0, pix_h = 0;
};
PresentInfo LastPresent();

// The one place that maps between window coordinates (points, as SDL reports the mouse) and game
// coordinates (the back buffer), through the same letterbox the present uses. False until something has
// been presented. The results are not clamped.
bool WindowToGame(float wx, float wy, float* gx, float* gy);
bool GameToWindow(float gx, float gy, float* wx, float* wy);
// How many game pixels one window point covers, per axis (1 when nothing has been presented).
void WindowToGameScale(float* sx, float* sy);

// Per-process statistics, logged once a second when BW1_GFX_LOG is set.
struct Stats
{
	uint32_t draws = 0, uploads = 0, upload_bytes = 0, readbacks = 0, flushes = 0, presents = 0, pipelines = 0,
	         performed = 0;
};
Stats& GetStats();

} // namespace bw1::gpu
