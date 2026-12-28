// DirectDraw 7 / Direct3D 7 object model on top of the GPU layer (gpu.h).
//
// Every surface owns CPU memory (the game Locks it and writes pixels) and, lazily, a GPU texture. For
// render targets the two copies are kept in sync by `cpu_valid` / `gpu_valid`:
//   cpu_valid: the CPU memory holds the current contents.
//   gpu_valid: the GPU texture holds the current contents.
// CPU writes (Unlock, software Blt) clear gpu_valid; GPU writes (draws, GPU Blt, clears) clear
// cpu_valid. Whichever side is needed is refreshed on demand (upload or flush + download).
#pragma once

#include <windows.h>
#include <ddraw.h>
#include <d3d.h>

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <vector>

#include "ddraw_pixel.h"
#include "gpu.h"

namespace bw1::dd
{

class DirectDraw;
class Surface;
class Device;

// Converts a D32 float depth image (0 near to 1 far; null means all far) to unsigned integers of `bytes` (2 or 4)
// with `max` the largest value, into `dst` with rows `pitch` bytes apart. Built optimized (see CMakeLists.txt).
void ConvertDepth(const float* src, uint8_t* dst, int pitch, int w, int h, uint32_t bytes, uint32_t max);

extern int g_log_level; // BW1_DD_LOG=1 logs formats and rare paths

void LogF(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// Surface memory below 4 GiB when the process was linked with a small __PAGEZERO (the decomp keeps some
// surface addresses in 32 bits); otherwise ordinary heap memory.
uint8_t* AllocSurfaceMemory(size_t bytes);
void FreeSurfaceMemory(uint8_t* p, size_t bytes);

class Palette final : public IDirectDrawPalette
{
public:
	ULONG refs = 1;
	uint32_t flags = 0;
	uint32_t entries[256] = {};
	STDMETHOD(QueryInterface)(REFIID riid, LPVOID* ppv) override;
	STDMETHOD_(ULONG, AddRef)() override { return ++refs; }
	STDMETHOD_(ULONG, Release)() override;
	STDMETHOD(GetCaps)(LPDWORD caps) override;
	STDMETHOD(GetEntries)(DWORD flags, DWORD start, DWORD count, LPPALETTEENTRY e) override;
	STDMETHOD(Initialize)(LPDIRECTDRAW, DWORD, LPPALETTEENTRY) override;
	STDMETHOD(SetEntries)(DWORD flags, DWORD start, DWORD count, LPPALETTEENTRY e) override;
};

class Clipper final : public IDirectDrawClipper
{
public:
	ULONG refs = 1;
	HWND hwnd = nullptr;
	STDMETHOD(QueryInterface)(REFIID riid, LPVOID* ppv) override;
	STDMETHOD_(ULONG, AddRef)() override { return ++refs; }
	STDMETHOD_(ULONG, Release)() override;
	STDMETHOD(GetClipList)(LPRECT, LPRGNDATA, LPDWORD) override;
	STDMETHOD(GetHWnd)(HWND* h) override;
	STDMETHOD(Initialize)(LPDIRECTDRAW, DWORD) override;
	STDMETHOD(IsClipListChanged)(BOOL*) override;
	STDMETHOD(SetClipList)(LPRGNDATA, DWORD) override;
	STDMETHOD(SetHWnd)(DWORD, HWND h) override;
};

class Surface final : public IDirectDrawSurface7
{
public:
	Surface(DirectDraw* dd);
	~Surface();

	ULONG refs = 1;
	DirectDraw* dd;

	DDSCAPS2 caps = {};
	int w = 0, h = 0;
	PixFmt fmt;
	int pitch = 0;
	uint8_t* mem = nullptr;
	size_t mem_bytes = 0;
	uint32_t desc_flags = 0;
	uint32_t mip_count = 0;

	bool is_primary = false;
	bool is_back = false;
	bool is_z = false;
	Surface* back = nullptr;  // primary: the flip chain's back buffer (owned)
	Surface* front = nullptr; // back buffer: its primary (not owned)
	Surface* zbuf = nullptr;  // back buffer: the attached Z buffer (owned)

	bool key_src_set = false, key_dst_set = false;
	DDCOLORKEY key_src = {}, key_dst = {};
	Clipper* clipper = nullptr;
	Palette* palette = nullptr;

	bool locked = false;
	bool lock_readonly = false;

	// GPU state.
	SDL_GPUTexture* tex = nullptr;
	bool tex_rt = false;
	bool tex_keyed = false; // the texture was converted with the source color key applied
	bool cpu_valid = true;
	bool gpu_valid = false;
	SDL_GPUTexture* depth_tex = nullptr; // Z buffers
	gpu::PendingDownload* z_pending = nullptr; // queued readback of depth_tex for the next LockZ
	bool z_valid = false;                      // mem holds a converted depth image
	bool z_unseen = false;                     // of nothing, because nothing was drawn (see gpu::Lazy)

	bool IsRenderTarget() const { return is_primary || is_back || (caps.dwCaps & DDSCAPS_3DDEVICE) != 0 || force_rt; }
	bool force_rt = false;

	bool AllocMemory();
	HRESULT LockZ(LPRECT rect, LPDDSURFACEDESC2 desc, DWORD flags);
	// Makes the CPU memory current (flushes and downloads from the GPU when needed).
	bool SyncToCPU();
	// Makes the GPU texture current (uploads when needed). `rt` requests render-target usage.
	bool SyncToGPU(bool rt);
	// Prepares the surface as a draw target. `overwrite_all`: the old contents will not be read.
	bool PrepareTarget(bool overwrite_all);
	void MarkCPUWritten()
	{
		cpu_valid = true;
		gpu_valid = false;
	}
	void MarkGPUWritten()
	{
		gpu_valid = true;
		cpu_valid = false;
	}
	SDL_GPUTexture* DepthTexture();
	void ReleaseGPU();
	void GetDesc(DDSURFACEDESC2* d);
	// Decodes a rectangle to tight RGBA8 (the key, if requested, becomes alpha 0).
	void DecodeToRGBA(int x, int y, int rw, int rh, uint8_t* rgba, bool apply_key);
	bool MatchesKey(uint32_t raw) const;

	// IUnknown
	STDMETHOD(QueryInterface)(REFIID riid, LPVOID* ppv) override;
	STDMETHOD_(ULONG, AddRef)() override { return ++refs; }
	STDMETHOD_(ULONG, Release)() override;
	// IDirectDrawSurface7
	STDMETHOD(AddAttachedSurface)(LPDIRECTDRAWSURFACE7) override;
	STDMETHOD(AddOverlayDirtyRect)(LPRECT) override;
	STDMETHOD(Blt)(LPRECT, LPDIRECTDRAWSURFACE7, LPRECT, DWORD, LPDDBLTFX) override;
	STDMETHOD(BltBatch)(LPDDBLTBATCH, DWORD, DWORD) override;
	STDMETHOD(BltFast)(DWORD, DWORD, LPDIRECTDRAWSURFACE7, LPRECT, DWORD) override;
	STDMETHOD(DeleteAttachedSurface)(DWORD, LPDIRECTDRAWSURFACE7) override;
	STDMETHOD(EnumAttachedSurfaces)(LPVOID, LPDDENUMSURFACESCALLBACK7) override;
	STDMETHOD(EnumOverlayZOrders)(DWORD, LPVOID, LPDDENUMSURFACESCALLBACK7) override;
	STDMETHOD(Flip)(LPDIRECTDRAWSURFACE7, DWORD) override;
	STDMETHOD(GetAttachedSurface)(LPDDSCAPS2, LPDIRECTDRAWSURFACE7*) override;
	STDMETHOD(GetBltStatus)(DWORD) override;
	STDMETHOD(GetCaps)(LPDDSCAPS2) override;
	STDMETHOD(GetClipper)(LPDIRECTDRAWCLIPPER*) override;
	STDMETHOD(GetColorKey)(DWORD, LPDDCOLORKEY) override;
	STDMETHOD(GetDC)(HDC*) override;
	STDMETHOD(GetFlipStatus)(DWORD) override;
	STDMETHOD(GetOverlayPosition)(LPLONG, LPLONG) override;
	STDMETHOD(GetPalette)(LPDIRECTDRAWPALETTE*) override;
	STDMETHOD(GetPixelFormat)(LPDDPIXELFORMAT) override;
	STDMETHOD(GetSurfaceDesc)(LPDDSURFACEDESC2) override;
	STDMETHOD(Initialize)(LPDIRECTDRAW, LPDDSURFACEDESC2) override;
	STDMETHOD(IsLost)() override;
	STDMETHOD(Lock)(LPRECT, LPDDSURFACEDESC2, DWORD, HANDLE) override;
	STDMETHOD(ReleaseDC)(HDC) override;
	STDMETHOD(Restore)() override;
	STDMETHOD(SetClipper)(LPDIRECTDRAWCLIPPER) override;
	STDMETHOD(SetColorKey)(DWORD, LPDDCOLORKEY) override;
	STDMETHOD(SetOverlayPosition)(LONG, LONG) override;
	STDMETHOD(SetPalette)(LPDIRECTDRAWPALETTE) override;
	STDMETHOD(Unlock)(LPRECT) override;
	STDMETHOD(UpdateOverlay)(LPRECT, LPDIRECTDRAWSURFACE7, LPRECT, DWORD, LPDDOVERLAYFX) override;
	STDMETHOD(UpdateOverlayDisplay)(DWORD) override;
	STDMETHOD(UpdateOverlayZOrder)(DWORD, LPDIRECTDRAWSURFACE7) override;
	STDMETHOD(GetDDInterface)(LPVOID*) override;
	STDMETHOD(PageLock)(DWORD) override;
	STDMETHOD(PageUnlock)(DWORD) override;
	STDMETHOD(SetSurfaceDesc)(LPDDSURFACEDESC2, DWORD) override;
	STDMETHOD(SetPrivateData)(REFGUID, LPVOID, DWORD, DWORD) override;
	STDMETHOD(GetPrivateData)(REFGUID, LPVOID, LPDWORD) override;
	STDMETHOD(FreePrivateData)(REFGUID) override;
	STDMETHOD(GetUniquenessValue)(LPDWORD) override;
	STDMETHOD(ChangeUniquenessValue)() override;
	STDMETHOD(SetPriority)(DWORD) override;
	STDMETHOD(GetPriority)(LPDWORD) override;
	STDMETHOD(SetLOD)(DWORD) override;
	STDMETHOD(GetLOD)(LPDWORD) override;

private:
	uint32_t uniqueness_ = 1;
	HRESULT Present();
};

// The IDirect3DTexture2 view of a surface (only Load is needed).
class Texture2 final : public IDirect3DTexture2
{
public:
	Texture2(Surface* s) : surface(s) { s->AddRef(); }
	~Texture2() { surface->Release(); }
	ULONG refs = 1;
	Surface* surface;
	STDMETHOD(QueryInterface)(REFIID riid, LPVOID* ppv) override;
	STDMETHOD_(ULONG, AddRef)() override { return ++refs; }
	STDMETHOD_(ULONG, Release)() override;
	STDMETHOD(GetHandle)(LPDIRECT3DDEVICE2, LPD3DTEXTUREHANDLE) override;
	STDMETHOD(PaletteChanged)(DWORD, DWORD) override;
	STDMETHOD(Load)(LPDIRECT3DTEXTURE2) override;
};

class DirectDraw final : public IDirectDraw7
{
public:
	DirectDraw();
	~DirectDraw();
	ULONG refs = 1;
	HWND hwnd = nullptr;
	DWORD coop = 0;
	int mode_w = 0, mode_h = 0, mode_bpp = 0;
	bool mode_set = false;
	Surface* primary = nullptr; // not owned
	Device* device = nullptr;   // not owned; the most recent Direct3D device

	PixFmt DisplayFormat() const;
	void DisplaySize(int* w, int* h) const;

	STDMETHOD(QueryInterface)(REFIID riid, LPVOID* ppv) override;
	STDMETHOD_(ULONG, AddRef)() override { return ++refs; }
	STDMETHOD_(ULONG, Release)() override;
	STDMETHOD(Compact)() override;
	STDMETHOD(CreateClipper)(DWORD, LPDIRECTDRAWCLIPPER*, IUnknown*) override;
	STDMETHOD(CreatePalette)(DWORD, LPPALETTEENTRY, LPDIRECTDRAWPALETTE*, IUnknown*) override;
	STDMETHOD(CreateSurface)(LPDDSURFACEDESC2, LPDIRECTDRAWSURFACE7*, IUnknown*) override;
	STDMETHOD(DuplicateSurface)(LPDIRECTDRAWSURFACE7, LPDIRECTDRAWSURFACE7*) override;
	STDMETHOD(EnumDisplayModes)(DWORD, LPDDSURFACEDESC2, LPVOID, LPDDENUMMODESCALLBACK2) override;
	STDMETHOD(EnumSurfaces)(DWORD, LPDDSURFACEDESC2, LPVOID, LPDDENUMSURFACESCALLBACK7) override;
	STDMETHOD(FlipToGDISurface)() override;
	STDMETHOD(GetCaps)(LPDDCAPS, LPDDCAPS) override;
	STDMETHOD(GetDisplayMode)(LPDDSURFACEDESC2) override;
	STDMETHOD(GetFourCCCodes)(LPDWORD, LPDWORD) override;
	STDMETHOD(GetGDISurface)(LPDIRECTDRAWSURFACE7*) override;
	STDMETHOD(GetMonitorFrequency)(LPDWORD) override;
	STDMETHOD(GetScanLine)(LPDWORD) override;
	STDMETHOD(GetVerticalBlankStatus)(LPBOOL) override;
	STDMETHOD(Initialize)(GUID*) override;
	STDMETHOD(RestoreDisplayMode)() override;
	STDMETHOD(SetCooperativeLevel)(HWND, DWORD) override;
	STDMETHOD(SetDisplayMode)(DWORD, DWORD, DWORD, DWORD, DWORD) override;
	STDMETHOD(WaitForVerticalBlank)(DWORD, HANDLE) override;
	STDMETHOD(GetAvailableVidMem)(LPDDSCAPS2, LPDWORD, LPDWORD) override;
	STDMETHOD(GetSurfaceFromDC)(HDC, LPDIRECTDRAWSURFACE7*) override;
	STDMETHOD(RestoreAllSurfaces)() override;
	STDMETHOD(TestCooperativeLevel)() override;
	STDMETHOD(GetDeviceIdentifier)(LPDDDEVICEIDENTIFIER2, DWORD) override;
	STDMETHOD(StartModeTest)(LPSIZE, DWORD, DWORD) override;
	STDMETHOD(EvaluateMode)(DWORD, DWORD*) override;
};

// Direct3D 7 ------------------------------------------------------------------------------------

class VertexBuffer final : public IDirect3DVertexBuffer7
{
public:
	ULONG refs = 1;
	DirectDraw* dd;
	D3DVERTEXBUFFERDESC desc = {};
	std::vector<uint8_t> data;
	bool locked = false;
	VertexBuffer(DirectDraw* d) : dd(d) { dd->AddRef(); }
	~VertexBuffer() { dd->Release(); }
	STDMETHOD(QueryInterface)(REFIID riid, LPVOID* ppv) override;
	STDMETHOD_(ULONG, AddRef)() override { return ++refs; }
	STDMETHOD_(ULONG, Release)() override;
	STDMETHOD(GetVertexBufferDesc)(LPD3DVERTEXBUFFERDESC) override;
	STDMETHOD(Lock)(DWORD, LPVOID*, LPDWORD) override;
	STDMETHOD(Unlock)() override;
	STDMETHOD(Optimize)(LPDIRECT3DDEVICE7, DWORD) override;
	STDMETHOD(ProcessVertices)(DWORD, DWORD, DWORD, LPDIRECT3DVERTEXBUFFER7, DWORD, LPDIRECT3DDEVICE7, DWORD) override;
};

class Direct3D final : public IDirect3D7
{
public:
	Direct3D(DirectDraw* d) : dd(d) { dd->AddRef(); }
	~Direct3D() { dd->Release(); }
	ULONG refs = 1;
	DirectDraw* dd;
	STDMETHOD(QueryInterface)(REFIID riid, LPVOID* ppv) override;
	STDMETHOD_(ULONG, AddRef)() override { return ++refs; }
	STDMETHOD_(ULONG, Release)() override;
	STDMETHOD(EnumDevices)(LPD3DENUMDEVICESCALLBACK7, LPVOID) override;
	STDMETHOD(CreateDevice)(REFCLSID, LPDIRECTDRAWSURFACE7, LPDIRECT3DDEVICE7*) override;
	STDMETHOD(CreateVertexBuffer)(LPD3DVERTEXBUFFERDESC, LPDIRECT3DVERTEXBUFFER7*, DWORD) override;
	STDMETHOD(EnumZBufferFormats)(REFCLSID, LPD3DENUMPIXELFORMATSCALLBACK, LPVOID) override;
	STDMETHOD(EvictManagedTextures)() override;
};

// Fills a device description for the T&L HAL device (also used by EnumDevices).
void FillDeviceDesc(D3DDEVICEDESC7* d, const GUID& kind);

// Window mapping for input: converts window pixels into game screen pixels using the last present.
bool WindowToScreen(float wx, float wy, int* sx, int* sy);

} // namespace bw1::dd
