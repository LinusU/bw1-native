// DirectDraw entry points, IDirectDraw7 (and the IDirectDraw / IDirectDraw2 views the game touches),
// palettes and clippers.
#include "ddraw_impl.h"

#include "platform.h"

#include <SDL3/SDL.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/mman.h>

namespace bw1::dd
{

int g_log_level = getenv("BW1_DD_LOG") ? atoi(getenv("BW1_DD_LOG")) : 0;

void LogF(const char* fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fputs("[ddraw] ", stderr);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
}

namespace
{

const GUID kIID_IUnknown = {0x00000000, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

} // namespace

bool IsIID(REFIID a, const GUID& b)
{
	return memcmp(&a, &b, sizeof(GUID)) == 0;
}
bool IsIUnknown(REFIID a) { return IsIID(a, kIID_IUnknown); }

// --- surface memory ---------------------------------------------------------------------------------

uint8_t* AllocSurfaceMemory(size_t bytes, bool prefer_low32)
{
	bytes = (bytes + 15) & ~(size_t)15;
	if (bytes == 0)
		bytes = 16;
	if (prefer_low32)
	{
		// Only possible when the executable was linked with a small __PAGEZERO; ask the kernel for a
		// low address and keep it only if the whole block is below 4 GiB.
		static uintptr_t next_hint = 0x10000000;
		for (int attempt = 0; attempt < 8; attempt++)
		{
			void* want = (void*)next_hint;
			void* p = mmap(want, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
			if (p != MAP_FAILED)
			{
				if ((uintptr_t)p + bytes < 0x100000000ull)
				{
					next_hint = ((uintptr_t)p + bytes + 0xfffff) & ~(uintptr_t)0xfffff;
					return (uint8_t*)p;
				}
				munmap(p, bytes);
			}
			next_hint += 0x4000000;
			if (next_hint + bytes >= 0x100000000ull)
				break;
		}
		static bool warned = false;
		if (!warned)
		{
			warned = true;
			LogF("no memory below 4 GiB (link with -Wl,-pagezero_size,0x4000 to get it); screen surface "
			     "addresses will not fit in 32 bits");
		}
	}
	void* p = calloc(1, bytes);
	return (uint8_t*)p;
}

void FreeSurfaceMemory(uint8_t* p, size_t bytes)
{
	if (!p)
		return;
	if ((uintptr_t)p < 0x100000000ull)
	{
		munmap(p, (bytes + 15) & ~(size_t)15);
		return;
	}
	free(p);
}

// --- Palette ---------------------------------------------------------------------------------------------

HRESULT Palette::QueryInterface(REFIID riid, LPVOID* ppv)
{
	if (IsIUnknown(riid) || IsIID(riid, IID_IDirectDrawPalette))
	{
		AddRef();
		*ppv = this;
		return S_OK;
	}
	*ppv = nullptr;
	return E_NOINTERFACE;
}
ULONG Palette::Release()
{
	ULONG r = --refs;
	if (!r)
		delete this;
	return r;
}
HRESULT Palette::GetCaps(LPDWORD caps)
{
	*caps = DDPCAPS_8BIT | DDPCAPS_ALLOW256;
	return DD_OK;
}
HRESULT Palette::GetEntries(DWORD, DWORD start, DWORD count, LPPALETTEENTRY e)
{
	for (DWORD i = 0; i < count && start + i < 256; i++)
	{
		uint32_t c = entries[start + i];
		e[i].peRed = (BYTE)(c >> 16);
		e[i].peGreen = (BYTE)(c >> 8);
		e[i].peBlue = (BYTE)c;
		e[i].peFlags = 0;
	}
	return DD_OK;
}
HRESULT Palette::Initialize(LPDIRECTDRAW, DWORD, LPPALETTEENTRY) { return DDERR_ALREADYINITIALIZED; }
HRESULT Palette::SetEntries(DWORD, DWORD start, DWORD count, LPPALETTEENTRY e)
{
	for (DWORD i = 0; i < count && start + i < 256; i++)
		entries[start + i] = 0xff000000u | e[i].peRed << 16 | e[i].peGreen << 8 | e[i].peBlue;
	return DD_OK;
}

// --- Clipper ---------------------------------------------------------------------------------------------

HRESULT Clipper::QueryInterface(REFIID riid, LPVOID* ppv)
{
	if (IsIUnknown(riid) || IsIID(riid, IID_IDirectDrawClipper))
	{
		AddRef();
		*ppv = this;
		return S_OK;
	}
	*ppv = nullptr;
	return E_NOINTERFACE;
}
ULONG Clipper::Release()
{
	ULONG r = --refs;
	if (!r)
		delete this;
	return r;
}
HRESULT Clipper::GetClipList(LPRECT, LPRGNDATA, LPDWORD) { return DDERR_NOCLIPLIST; }
HRESULT Clipper::GetHWnd(HWND* h)
{
	*h = hwnd;
	return DD_OK;
}
HRESULT Clipper::Initialize(LPDIRECTDRAW, DWORD) { return DDERR_ALREADYINITIALIZED; }
HRESULT Clipper::IsClipListChanged(BOOL* changed)
{
	*changed = FALSE;
	return DD_OK;
}
HRESULT Clipper::SetClipList(LPRGNDATA, DWORD) { return DD_OK; }
HRESULT Clipper::SetHWnd(DWORD, HWND h)
{
	hwnd = h;
	return DD_OK;
}

// --- IDirectDraw / IDirectDraw2 views ---------------------------------------------------------------------

namespace
{

class DD1 final : public IDirectDraw
{
public:
	explicit DD1(DirectDraw* c) : core(c) { core->AddRef(); }
	~DD1() { core->Release(); }
	ULONG refs = 1;
	DirectDraw* core;
	STDMETHOD(QueryInterface)(REFIID riid, LPVOID* ppv) override { return core->QueryInterface(riid, ppv); }
	STDMETHOD_(ULONG, AddRef)() override { return ++refs; }
	STDMETHOD_(ULONG, Release)() override
	{
		ULONG r = --refs;
		if (!r)
			delete this;
		return r;
	}
	STDMETHOD(Compact)() override { return DD_OK; }
	STDMETHOD(CreateClipper)(DWORD f, LPDIRECTDRAWCLIPPER* c, IUnknown* u) override
	{
		return core->CreateClipper(f, c, u);
	}
	STDMETHOD(CreatePalette)(DWORD f, LPPALETTEENTRY e, LPDIRECTDRAWPALETTE* p, IUnknown* u) override
	{
		return core->CreatePalette(f, e, p, u);
	}
	STDMETHOD(CreateSurface)(LPDDSURFACEDESC, LPDIRECTDRAWSURFACE*, IUnknown*) override
	{
		BW1_UNIMPLEMENTED("IDirectDraw::CreateSurface (DirectDraw 1 surfaces)");
	}
	STDMETHOD(DuplicateSurface)(LPDIRECTDRAWSURFACE, LPDIRECTDRAWSURFACE*) override
	{
		BW1_UNIMPLEMENTED("IDirectDraw::DuplicateSurface");
	}
	STDMETHOD(EnumDisplayModes)(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMMODESCALLBACK) override
	{
		BW1_UNIMPLEMENTED("IDirectDraw::EnumDisplayModes");
	}
	STDMETHOD(EnumSurfaces)(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMSURFACESCALLBACK) override
	{
		BW1_UNIMPLEMENTED("IDirectDraw::EnumSurfaces");
	}
	STDMETHOD(FlipToGDISurface)() override { return DD_OK; }
	STDMETHOD(GetCaps)(LPDDCAPS a, LPDDCAPS b) override { return core->GetCaps(a, b); }
	STDMETHOD(GetDisplayMode)(LPDDSURFACEDESC) override { BW1_UNIMPLEMENTED("IDirectDraw::GetDisplayMode"); }
	STDMETHOD(GetFourCCCodes)(LPDWORD a, LPDWORD b) override { return core->GetFourCCCodes(a, b); }
	STDMETHOD(GetGDISurface)(LPDIRECTDRAWSURFACE*) override { BW1_UNIMPLEMENTED("IDirectDraw::GetGDISurface"); }
	STDMETHOD(GetMonitorFrequency)(LPDWORD f) override { return core->GetMonitorFrequency(f); }
	STDMETHOD(GetScanLine)(LPDWORD l) override { return core->GetScanLine(l); }
	STDMETHOD(GetVerticalBlankStatus)(LPBOOL b) override { return core->GetVerticalBlankStatus(b); }
	STDMETHOD(Initialize)(GUID*) override { return DDERR_ALREADYINITIALIZED; }
	STDMETHOD(RestoreDisplayMode)() override { return core->RestoreDisplayMode(); }
	STDMETHOD(SetCooperativeLevel)(HWND h, DWORD f) override { return core->SetCooperativeLevel(h, f); }
	STDMETHOD(SetDisplayMode)(DWORD w, DWORD h, DWORD bpp) override { return core->SetDisplayMode(w, h, bpp, 0, 0); }
	STDMETHOD(WaitForVerticalBlank)(DWORD f, HANDLE e) override { return core->WaitForVerticalBlank(f, e); }
};

class DD2 final : public IDirectDraw2
{
public:
	explicit DD2(DirectDraw* c) : core(c) { core->AddRef(); }
	~DD2() { core->Release(); }
	ULONG refs = 1;
	DirectDraw* core;
	STDMETHOD(QueryInterface)(REFIID riid, LPVOID* ppv) override { return core->QueryInterface(riid, ppv); }
	STDMETHOD_(ULONG, AddRef)() override { return ++refs; }
	STDMETHOD_(ULONG, Release)() override
	{
		ULONG r = --refs;
		if (!r)
			delete this;
		return r;
	}
	STDMETHOD(Compact)() override { return DD_OK; }
	STDMETHOD(CreateClipper)(DWORD f, LPDIRECTDRAWCLIPPER* c, IUnknown* u) override
	{
		return core->CreateClipper(f, c, u);
	}
	STDMETHOD(CreatePalette)(DWORD f, LPPALETTEENTRY e, LPDIRECTDRAWPALETTE* p, IUnknown* u) override
	{
		return core->CreatePalette(f, e, p, u);
	}
	STDMETHOD(CreateSurface)(LPDDSURFACEDESC, LPDIRECTDRAWSURFACE*, IUnknown*) override
	{
		BW1_UNIMPLEMENTED("IDirectDraw2::CreateSurface");
	}
	STDMETHOD(DuplicateSurface)(LPDIRECTDRAWSURFACE, LPDIRECTDRAWSURFACE*) override
	{
		BW1_UNIMPLEMENTED("IDirectDraw2::DuplicateSurface");
	}
	STDMETHOD(EnumDisplayModes)(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMMODESCALLBACK) override
	{
		BW1_UNIMPLEMENTED("IDirectDraw2::EnumDisplayModes");
	}
	STDMETHOD(EnumSurfaces)(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMSURFACESCALLBACK) override
	{
		BW1_UNIMPLEMENTED("IDirectDraw2::EnumSurfaces");
	}
	STDMETHOD(FlipToGDISurface)() override { return DD_OK; }
	STDMETHOD(GetCaps)(LPDDCAPS a, LPDDCAPS b) override { return core->GetCaps(a, b); }
	STDMETHOD(GetDisplayMode)(LPDDSURFACEDESC) override { BW1_UNIMPLEMENTED("IDirectDraw2::GetDisplayMode"); }
	STDMETHOD(GetFourCCCodes)(LPDWORD a, LPDWORD b) override { return core->GetFourCCCodes(a, b); }
	STDMETHOD(GetGDISurface)(LPDIRECTDRAWSURFACE*) override { BW1_UNIMPLEMENTED("IDirectDraw2::GetGDISurface"); }
	STDMETHOD(GetMonitorFrequency)(LPDWORD f) override { return core->GetMonitorFrequency(f); }
	STDMETHOD(GetScanLine)(LPDWORD l) override { return core->GetScanLine(l); }
	STDMETHOD(GetVerticalBlankStatus)(LPBOOL b) override { return core->GetVerticalBlankStatus(b); }
	STDMETHOD(Initialize)(GUID*) override { return DDERR_ALREADYINITIALIZED; }
	STDMETHOD(RestoreDisplayMode)() override { return core->RestoreDisplayMode(); }
	STDMETHOD(SetCooperativeLevel)(HWND h, DWORD f) override { return core->SetCooperativeLevel(h, f); }
	STDMETHOD(SetDisplayMode)(DWORD w, DWORD h, DWORD bpp, DWORD r, DWORD f) override
	{
		return core->SetDisplayMode(w, h, bpp, r, f);
	}
	STDMETHOD(WaitForVerticalBlank)(DWORD f, HANDLE e) override { return core->WaitForVerticalBlank(f, e); }
	STDMETHOD(GetAvailableVidMem)(LPDDSCAPS caps, LPDWORD total, LPDWORD free) override
	{
		DDSCAPS2 c2 = {};
		c2.dwCaps = caps ? caps->dwCaps : 0;
		return core->GetAvailableVidMem(&c2, total, free);
	}
};

} // namespace

// --- DirectDraw ------------------------------------------------------------------------------------------

DirectDraw::DirectDraw() {}
DirectDraw::~DirectDraw() {}

ULONG DirectDraw::Release()
{
	ULONG r = --refs;
	if (!r)
		delete this;
	return r;
}

PixFmt DirectDraw::DisplayFormat() const
{
	switch (mode_set ? mode_bpp : 32)
	{
	case 8: return PixFmt::Pal8();
	case 15: return PixFmt::Xrgb1555();
	case 16: return PixFmt::Rgb565();
	case 24: {
		PixFmt f = PixFmt::Xrgb8888();
		f.bpp = 24;
		return f;
	}
	default: return PixFmt::Xrgb8888();
	}
}

void DirectDraw::DisplaySize(int* ow, int* oh) const
{
	if (mode_set)
	{
		*ow = mode_w;
		*oh = mode_h;
		return;
	}
	// Windowed: the primary surface is the window's client area.
	SDL_Window* win = bw1::MainSDLWindow ? bw1::MainSDLWindow() : nullptr;
	int w = 0, h = 0;
	if (win)
		SDL_GetWindowSizeInPixels(win, &w, &h);
	*ow = w > 0 ? w : 640;
	*oh = h > 0 ? h : 480;
}

HRESULT DirectDraw::QueryInterface(REFIID riid, LPVOID* ppv)
{
	if (!ppv)
		return E_POINTER;
	*ppv = nullptr;
	if (IsIUnknown(riid) || IsIID(riid, IID_IDirectDraw7))
	{
		AddRef();
		*ppv = static_cast<IDirectDraw7*>(this);
		return S_OK;
	}
	if (IsIID(riid, IID_IDirectDraw2))
	{
		*ppv = static_cast<IDirectDraw2*>(new DD2(this));
		return S_OK;
	}
	if (IsIID(riid, IID_IDirectDraw))
	{
		*ppv = static_cast<IDirectDraw*>(new DD1(this));
		return S_OK;
	}
	if (IsIID(riid, IID_IDirect3D7))
	{
		*ppv = static_cast<IDirect3D7*>(new Direct3D(this));
		return S_OK;
	}
	if (g_log_level)
		LogF("DirectDraw::QueryInterface: unsupported interface %08x", riid.Data1);
	return E_NOINTERFACE;
}

HRESULT DirectDraw::Compact() { return DD_OK; }

HRESULT DirectDraw::CreateClipper(DWORD, LPDIRECTDRAWCLIPPER* out, IUnknown*)
{
	*out = new Clipper();
	return DD_OK;
}

HRESULT DirectDraw::CreatePalette(DWORD flags, LPPALETTEENTRY e, LPDIRECTDRAWPALETTE* out, IUnknown*)
{
	Palette* p = new Palette();
	p->flags = flags;
	if (e)
		p->SetEntries(0, 0, 256, e);
	*out = p;
	return DD_OK;
}

HRESULT DirectDraw::DuplicateSurface(LPDIRECTDRAWSURFACE7, LPDIRECTDRAWSURFACE7*)
{
	BW1_UNIMPLEMENTED("IDirectDraw7::DuplicateSurface");
}

HRESULT DirectDraw::EnumDisplayModes(DWORD flags, LPDDSURFACEDESC2 filter, LPVOID ctx, LPDDENUMMODESCALLBACK2 cb)
{
	static const int sizes[][2] = {{640, 480},  {800, 600},   {1024, 768},  {1152, 864},
	                               {1280, 720}, {1280, 1024}, {1600, 1200}};
	static const int depths[] = {16, 32};
	for (const auto& s : sizes)
	{
		for (int bpp : depths)
		{
			if (filter && (filter->dwFlags & DDSD_WIDTH) && (int)filter->dwWidth != s[0])
				continue;
			if (filter && (filter->dwFlags & DDSD_HEIGHT) && (int)filter->dwHeight != s[1])
				continue;
			if (filter && (filter->dwFlags & DDSD_PIXELFORMAT) && (int)filter->ddpfPixelFormat.dwRGBBitCount != bpp)
				continue;
			DDSURFACEDESC2 d;
			memset(&d, 0, sizeof(d));
			d.dwSize = sizeof(d);
			d.dwFlags = DDSD_HEIGHT | DDSD_WIDTH | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
			d.dwWidth = s[0];
			d.dwHeight = s[1];
			d.dwRefreshRate = 60;
			PixFmt f = bpp == 16 ? PixFmt::Rgb565() : PixFmt::Xrgb8888();
			ToDDPF(f, &d.ddpfPixelFormat);
			d.lPitch = s[0] * bpp / 8;
			if (cb(&d, ctx) == DDENUMRET_CANCEL)
				return DD_OK;
		}
	}
	return DD_OK;
}

HRESULT DirectDraw::EnumSurfaces(DWORD, LPDDSURFACEDESC2, LPVOID, LPDDENUMSURFACESCALLBACK7) { return DD_OK; }
HRESULT DirectDraw::FlipToGDISurface() { return DD_OK; }

HRESULT DirectDraw::GetCaps(LPDDCAPS drv, LPDDCAPS hel)
{
	auto fill = [&](LPDDCAPS c, bool hw) {
		if (!c)
			return;
		DWORD size = c->dwSize;
		memset(c, 0, sizeof(DDCAPS));
		c->dwSize = size ? size : sizeof(DDCAPS);
		c->dwCaps = DDCAPS_3D | DDCAPS_BLT | DDCAPS_BLTCOLORFILL | DDCAPS_BLTSTRETCH | DDCAPS_COLORKEY |
		            DDCAPS_PALETTE | DDCAPS_CANBLTSYSMEM | DDCAPS_BLTDEPTHFILL | DDCAPS_CANCLIP |
		            DDCAPS_CANCLIPSTRETCHED | DDCAPS_GDI;
		if (!hw)
			c->dwCaps &= ~DDCAPS_3D;
		c->dwCaps2 = DDCAPS2_CANRENDERWINDOWED | DDCAPS2_NOPAGELOCKREQUIRED | DDCAPS2_WIDESURFACES |
		             DDCAPS2_CANBOBINTERLEAVED * 0;
		c->dwCKeyCaps = DDCKEYCAPS_SRCBLT | DDCKEYCAPS_DESTBLT;
		c->dwFXCaps = DDFXCAPS_BLTSTRETCHX | DDFXCAPS_BLTSTRETCHY | DDFXCAPS_BLTSHRINKX | DDFXCAPS_BLTSHRINKY;
		c->dwPalCaps = DDPCAPS_8BIT | DDPCAPS_PRIMARYSURFACE;
		c->dwZBufferBitDepths = DDBD_16 | DDBD_24 | DDBD_32;
		if (hw)
		{
			c->dwVidMemTotal = 512u << 20;
			c->dwVidMemFree = 384u << 20;
		}
		c->ddsCaps.dwCaps = DDSCAPS_BACKBUFFER | DDSCAPS_COMPLEX | DDSCAPS_FLIP | DDSCAPS_FRONTBUFFER |
		                    DDSCAPS_OFFSCREENPLAIN | DDSCAPS_PALETTE | DDSCAPS_PRIMARYSURFACE | DDSCAPS_SYSTEMMEMORY |
		                    DDSCAPS_TEXTURE | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY | DDSCAPS_ZBUFFER |
		                    DDSCAPS_MIPMAP | DDSCAPS_LOCALVIDMEM;
		c->dwNumFourCCCodes = 3;
	};
	fill(drv, true);
	fill(hel, false);
	return DD_OK;
}

HRESULT DirectDraw::GetDisplayMode(LPDDSURFACEDESC2 d)
{
	int w, h;
	DisplaySize(&w, &h);
	PixFmt f = DisplayFormat();
	DWORD size = d->dwSize;
	memset(d, 0, sizeof(*d));
	d->dwSize = size;
	d->dwFlags = DDSD_HEIGHT | DDSD_WIDTH | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
	d->dwWidth = w;
	d->dwHeight = h;
	d->dwRefreshRate = 60;
	d->lPitch = RowBytes(f, w);
	ToDDPF(f, &d->ddpfPixelFormat);
	return DD_OK;
}

HRESULT DirectDraw::GetFourCCCodes(LPDWORD count, LPDWORD codes)
{
	const DWORD list[3] = {PixFmt::kDXT1, PixFmt::kDXT3, PixFmt::kDXT5};
	if (codes)
		for (DWORD i = 0; i < 3 && i < *count; i++)
			codes[i] = list[i];
	*count = 3;
	return DD_OK;
}

HRESULT DirectDraw::GetGDISurface(LPDIRECTDRAWSURFACE7* out)
{
	if (!primary)
		return DDERR_NOTFOUND;
	primary->AddRef();
	*out = primary;
	return DD_OK;
}
HRESULT DirectDraw::GetMonitorFrequency(LPDWORD f)
{
	*f = 60;
	return DD_OK;
}
HRESULT DirectDraw::GetScanLine(LPDWORD l)
{
	*l = 0;
	return DD_OK;
}
HRESULT DirectDraw::GetVerticalBlankStatus(LPBOOL b)
{
	*b = FALSE;
	return DD_OK;
}
HRESULT DirectDraw::Initialize(GUID*) { return DDERR_ALREADYINITIALIZED; }
HRESULT DirectDraw::RestoreDisplayMode() { return DD_OK; }

HRESULT DirectDraw::SetCooperativeLevel(HWND h, DWORD flags)
{
	hwnd = h;
	coop = flags;
	return DD_OK;
}

HRESULT DirectDraw::SetDisplayMode(DWORD w, DWORD h, DWORD bpp, DWORD, DWORD)
{
	mode_w = (int)w;
	mode_h = (int)h;
	mode_bpp = (int)bpp;
	mode_set = true;
	if (g_log_level)
		LogF("SetDisplayMode %ux%ux%u", w, h, bpp);
	return DD_OK;
}

HRESULT DirectDraw::WaitForVerticalBlank(DWORD, HANDLE) { return DD_OK; }

HRESULT DirectDraw::GetAvailableVidMem(LPDDSCAPS2, LPDWORD total, LPDWORD free)
{
	if (total)
		*total = 512u << 20;
	if (free)
		*free = 384u << 20;
	return DD_OK;
}

HRESULT DirectDraw::GetSurfaceFromDC(HDC, LPDIRECTDRAWSURFACE7*) { BW1_UNIMPLEMENTED("IDirectDraw7::GetSurfaceFromDC"); }
HRESULT DirectDraw::RestoreAllSurfaces() { return DD_OK; }
HRESULT DirectDraw::TestCooperativeLevel() { return DD_OK; }

HRESULT DirectDraw::GetDeviceIdentifier(LPDDDEVICEIDENTIFIER2 id, DWORD)
{
	memset(id, 0, sizeof(*id));
	strcpy(id->szDriver, "bw1native.drv");
	strcpy(id->szDescription, "Native SDL GPU renderer");
	id->liDriverVersion.QuadPart = 0x0004000700000001ll;
	id->dwVendorId = 0x106B;
	id->dwDeviceId = 0x0001;
	id->dwSubSysId = 0;
	id->dwRevision = 1;
	id->guidDeviceIdentifier = {0x6b77316e, 0x6174, 0x4976, {0x65, 0x62, 0x77, 0x31, 0x6e, 0x61, 0x74, 0x31}};
	id->dwWHQLLevel = 1;
	return DD_OK;
}

HRESULT DirectDraw::StartModeTest(LPSIZE, DWORD, DWORD) { BW1_UNIMPLEMENTED("IDirectDraw7::StartModeTest"); }
HRESULT DirectDraw::EvaluateMode(DWORD, DWORD*) { BW1_UNIMPLEMENTED("IDirectDraw7::EvaluateMode"); }

} // namespace bw1::dd

// --- entry points -----------------------------------------------------------------------------------------

namespace
{

// NULL, all-zero and the DDCREATE_* pseudo GUIDs all name the primary display.
bool IsPrimaryDevice(const GUID* g)
{
	if (!g || (uintptr_t)g <= 2)
		return true;
	static const GUID zero = {};
	return memcmp(g, &zero, sizeof(GUID)) == 0;
}

} // namespace

HRESULT WINAPI DirectDrawCreateEx(GUID* guid, LPVOID* out, REFIID iid, IUnknown* outer)
{
	if (!out || outer)
		return DDERR_INVALIDPARAMS;
	if (!IsPrimaryDevice(guid))
		return DDERR_INVALIDDIRECTDRAWGUID;
	if (!bw1::dd::IsIID(iid, IID_IDirectDraw7))
		return DDERR_INVALIDPARAMS;
	bw1::gpu::Guard g;
	*out = static_cast<IDirectDraw7*>(new bw1::dd::DirectDraw());
	return DD_OK;
}

HRESULT WINAPI DirectDrawCreate(GUID* guid, LPDIRECTDRAW* out, IUnknown* outer)
{
	if (!out || outer)
		return DDERR_INVALIDPARAMS;
	if (!IsPrimaryDevice(guid))
		return DDERR_INVALIDDIRECTDRAWGUID;
	bw1::gpu::Guard g;
	bw1::dd::DirectDraw* core = new bw1::dd::DirectDraw();
	LPVOID p = nullptr;
	core->QueryInterface(IID_IDirectDraw, &p);
	core->Release();
	*out = (LPDIRECTDRAW)p;
	return DD_OK;
}

HRESULT WINAPI DirectDrawEnumerateA(LPDDENUMCALLBACKA cb, LPVOID ctx)
{
	if (!cb)
		return DDERR_INVALIDPARAMS;
	char desc[] = "Primary Display Driver";
	char name[] = "display";
	cb(nullptr, desc, name, ctx);
	return DD_OK;
}

HRESULT WINAPI DirectDrawCreateClipper(DWORD, LPDIRECTDRAWCLIPPER* out, IUnknown*)
{
	*out = new bw1::dd::Clipper();
	return DD_OK;
}
