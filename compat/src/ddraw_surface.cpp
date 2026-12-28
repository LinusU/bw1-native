// IDirectDrawSurface7: CPU memory + lazily synchronized GPU texture, Lock/Unlock, Blt, Flip.
#include "ddraw_impl.h"
#include "frame_replay.h"

#include "../shaders/ff_uniforms.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace bw1::dd
{

bool IsIID(REFIID a, const GUID& b);
bool IsIUnknown(REFIID a);

namespace
{

inline int RW(const RECT& r) { return (int)(r.right - r.left); }
inline int RH(const RECT& r) { return (int)(r.bottom - r.top); }

void SetIdentity(float m[16])
{
	memset(m, 0, 16 * sizeof(float));
	m[0] = m[5] = m[10] = m[15] = 1.0f;
}

// Uniforms for a 2D, pre-transformed draw with texture stage 0 selecting the texture color.
void Setup2D(FFUniforms* u, int tw, int th, uint32_t flags, bool textured)
{
	memset(u, 0, sizeof(*u));
	SetIdentity(u->world);
	SetIdentity(u->view);
	SetIdentity(u->proj);
	SetIdentity(u->normal_mat);
	u->rt[0] = (float)tw;
	u->rt[1] = (float)th;
	u->rt[2] = (float)tw;
	u->rt[3] = (float)th;
	u->flags[0] = FF_PRETRANSFORMED | flags;
	for (int i = 0; i < 4; i++)
		u->tfactor[i] = 1.0f;
	for (int s = 0; s < 2; s++)
		SetIdentity(u->stages[s].texmat);
	// D3DTOP_SELECTARG1 = 2, D3DTA_TEXTURE = 2, D3DTA_CURRENT = 1, D3DTOP_DISABLE = 1.
	u->stages[0].ops[0] = 2;
	u->stages[0].ops[1] = 2;
	u->stages[0].ops[2] = 1;
	u->stages[0].ops[3] = 1;
	u->stages[0].ops2[2] = 0;
	u->stages[0].ops2[3] = textured ? 1 : 0;
	u->stages[1].ops[0] = 1;
	u->stages[1].ops[3] = 1;
}

void MakeQuad(gpu::Vertex v[4], const RECT& d, const RECT& s, int sw, int sh, const uint8_t color[4])
{
	float x0 = (float)d.left - 0.5f, x1 = (float)d.right - 0.5f;
	float y0 = (float)d.top - 0.5f, y1 = (float)d.bottom - 0.5f;
	float u0 = (float)s.left / sw, u1 = (float)s.right / sw;
	float v0 = (float)s.top / sh, v1 = (float)s.bottom / sh;
	float xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1};
	float us[4] = {u0, u1, u1, u0}, vs[4] = {v0, v0, v1, v1};
	for (int i = 0; i < 4; i++)
	{
		memset(&v[i], 0, sizeof(gpu::Vertex));
		v[i].pos[0] = xs[i];
		v[i].pos[1] = ys[i];
		v[i].pos[2] = 0.0f;
		v[i].pos[3] = 1.0f;
		memcpy(v[i].diffuse, color, 4);
		v[i].uv0[0] = us[i];
		v[i].uv0[1] = vs[i];
	}
}

const uint32_t kQuadIndices[6] = {0, 1, 2, 0, 2, 3};

} // namespace

// --- Surface: memory and synchronization ------------------------------------------------------------

Surface::Surface(DirectDraw* d) : dd(d)
{
	dd->AddRef();
}

Surface::~Surface()
{
	if (tex)
		gpu::DestroyTexture(tex);
	if (z_pending)
		gpu::DownloadCancel(z_pending);
	if (depth_tex)
		gpu::DestroyTexture(depth_tex);
	if (mem)
		FreeSurfaceMemory(mem, mem_bytes);
	if (back)
	{
		back->front = nullptr;
		back->Release();
	}
	if (zbuf)
		zbuf->Release();
	if (clipper)
		clipper->Release();
	if (palette)
		palette->Release();
	if (dd->primary == this)
		dd->primary = nullptr;
	dd->Release();
}

ULONG Surface::Release()
{
	gpu::Guard g;
	ULONG r = --refs;
	if (!r)
		delete this;
	return r;
}

bool Surface::AllocMemory()
{
	if (is_z)
	{
		pitch = 0;
		return true;
	}
	pitch = (int)RowBytes(fmt, w);
	if (!fmt.IsDXT())
		pitch = (pitch + 3) & ~3;
	mem_bytes = fmt.IsDXT() ? ImageBytes(fmt, w, h) : (size_t)pitch * h;
	mem = AllocSurfaceMemory(mem_bytes);
	return mem != nullptr;
}

bool Surface::MatchesKey(uint32_t raw) const
{
	if (!key_src_set)
		return false;
	uint32_t mask = fmt.r | fmt.g | fmt.b;
	if (!mask || fmt.IsIndexed())
		mask = 0xffffffffu;
	raw &= mask;
	return raw >= (key_src.dwColorSpaceLowValue & mask) && raw <= (key_src.dwColorSpaceHighValue & mask);
}

void Surface::DecodeToRGBA(int x, int y, int rw, int rh, uint8_t* rgba, bool apply_key)
{
	DecodeRect(fmt, mem, pitch, w, h, x, y, rw, rh, rgba, palette ? palette->entries : nullptr);
	if (apply_key && key_src_set && !fmt.IsDXT())
	{
		for (int j = 0; j < rh; j++)
			for (int i = 0; i < rw; i++)
				if (MatchesKey(ReadRaw(fmt, mem, pitch, x + i, y + j)))
					rgba[((size_t)j * rw + i) * 4 + 3] = 0;
	}
}

bool Surface::SyncToCPU()
{
	if (cpu_valid || is_z)
		return true;
	if (!tex)
	{
		cpu_valid = true;
		return true;
	}
	std::vector<uint8_t> rgba((size_t)w * h * 4);
	if (!gpu::Download(tex, w, h, rgba.data()))
		return false;
	EncodeRect(fmt, mem, pitch, w, h, 0, 0, w, h, rgba.data(), palette ? palette->entries : nullptr);
	cpu_valid = true;
	return true;
}

bool Surface::SyncToGPU(bool rt)
{
	if (is_z)
		return false;
	bool want_rt = rt || IsRenderTarget();
	if (tex && want_rt && !tex_rt)
	{
		gpu::DestroyTexture(tex);
		tex = nullptr;
		gpu_valid = false;
	}
	if (!tex)
	{
		tex = gpu::CreateColorTexture(w, h, want_rt);
		tex_rt = want_rt;
		gpu_valid = false;
		if (!tex)
			return false;
	}
	if (!gpu_valid)
	{
		std::vector<uint8_t> rgba((size_t)w * h * 4);
		DecodeToRGBA(0, 0, w, h, rgba.data(), true);
		gpu::CmdUpload(tex, 0, 0, w, h, rgba.data());
		gpu_valid = true;
	}
	return true;
}

bool Surface::PrepareTarget(bool overwrite_all)
{
	if (!tex || !tex_rt)
	{
		if (tex)
		{
			gpu::DestroyTexture(tex);
			tex = nullptr;
			gpu_valid = false;
		}
		tex = gpu::CreateColorTexture(w, h, true);
		tex_rt = true;
		if (!tex)
			return false;
		gpu_valid = false;
	}
	if (!gpu_valid)
	{
		if (overwrite_all)
		{
			gpu_valid = true;
		}
		else
		{
			std::vector<uint8_t> rgba((size_t)w * h * 4);
			DecodeToRGBA(0, 0, w, h, rgba.data(), false);
			gpu::CmdUpload(tex, 0, 0, w, h, rgba.data());
			gpu_valid = true;
		}
	}
	return true;
}

SDL_GPUTexture* Surface::DepthTexture()
{
	if (!depth_tex)
		depth_tex = gpu::CreateDepthTexture(w, h);
	return depth_tex;
}

void Surface::ReleaseGPU()
{
	if (tex)
	{
		gpu::DestroyTexture(tex);
		tex = nullptr;
	}
	gpu_valid = false;
}

void Surface::GetDesc(DDSURFACEDESC2* d)
{
	DWORD size = d->dwSize;
	memset(d, 0, sizeof(*d));
	d->dwSize = size;
	d->dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
	d->dwWidth = w;
	d->dwHeight = h;
	d->ddsCaps = caps;
	ToDDPF(fmt, &d->ddpfPixelFormat);
	if (is_z)
	{
		// no pitch
	}
	else if (fmt.IsDXT())
	{
		d->dwFlags |= DDSD_LINEARSIZE;
		d->dwLinearSize = (DWORD)ImageBytes(fmt, w, h);
	}
	else
	{
		d->dwFlags |= DDSD_PITCH;
		d->lPitch = pitch;
	}
	if (mip_count)
	{
		d->dwFlags |= DDSD_MIPMAPCOUNT;
		d->dwMipMapCount = mip_count;
	}
	if (key_src_set)
	{
		d->dwFlags |= DDSD_CKSRCBLT;
		d->ddckCKSrcBlt = key_src;
	}
	if (back && is_primary)
	{
		d->dwFlags |= DDSD_BACKBUFFERCOUNT;
		d->dwBackBufferCount = 1;
	}
}

// --- COM plumbing ----------------------------------------------------------------------------------------

HRESULT Surface::QueryInterface(REFIID riid, LPVOID* ppv)
{
	gpu::Guard g;
	if (!ppv)
		return E_POINTER;
	*ppv = nullptr;
	if (IsIUnknown(riid) || IsIID(riid, IID_IDirectDrawSurface7))
	{
		AddRef();
		*ppv = static_cast<IDirectDrawSurface7*>(this);
		return S_OK;
	}
	if (IsIID(riid, IID_IDirect3DTexture2))
	{
		*ppv = static_cast<IDirect3DTexture2*>(new Texture2(this));
		return S_OK;
	}
	if (g_log_level)
		LogF("Surface::QueryInterface: unsupported interface %08x", riid.Data1);
	return E_NOINTERFACE;
}

HRESULT Texture2::QueryInterface(REFIID riid, LPVOID* ppv)
{
	if (IsIUnknown(riid) || IsIID(riid, IID_IDirect3DTexture2))
	{
		AddRef();
		*ppv = static_cast<IDirect3DTexture2*>(this);
		return S_OK;
	}
	return surface->QueryInterface(riid, ppv);
}

ULONG Texture2::Release()
{
	ULONG r = --refs;
	if (!r)
	{
		gpu::Guard g;
		delete this;
	}
	return r;
}

HRESULT Texture2::GetHandle(LPDIRECT3DDEVICE2, LPD3DTEXTUREHANDLE) { BW1_UNIMPLEMENTED("IDirect3DTexture2::GetHandle"); }
HRESULT Texture2::PaletteChanged(DWORD, DWORD) { return DD_OK; }

namespace
{
HRESULT BltCore(Surface* dst, const RECT* drect, Surface* src, const RECT* srect, DWORD flags, DWORD fill_color);
}

HRESULT Texture2::Load(LPDIRECT3DTEXTURE2 from)
{
	gpu::Guard g;
	if (!from)
		return DDERR_INVALIDPARAMS;
	Surface* src = static_cast<Texture2*>(from)->surface;
	return BltCore(surface, nullptr, src, nullptr, 0, 0);
}

// --- Blt -------------------------------------------------------------------------------------------------

namespace
{

HRESULT PresentSurface(Surface* s, const RECT& r)
{
	if (!s->SyncToGPU(s->IsRenderTarget()))
		return DDERR_GENERIC;
	gpu::CmdPresent(s->tex, s->w, s->h, r.left, r.top, RW(r), RH(r));
	return DD_OK;
}

void FillCpu(Surface* dst, const RECT& d, uint32_t raw)
{
	uint32_t bytes = (dst->fmt.bpp + 7) / 8;
	for (int y = d.top; y < d.bottom; y++)
	{
		uint8_t* row = dst->mem + (size_t)y * dst->pitch + (size_t)d.left * bytes;
		if (bytes == 1)
			memset(row, (int)raw, RW(d));
		else if (bytes == 2)
			for (int x = 0; x < RW(d); x++)
				((uint16_t*)row)[x] = (uint16_t)raw;
		else if (bytes == 4)
			for (int x = 0; x < RW(d); x++)
				((uint32_t*)row)[x] = raw;
		else
			for (int x = 0; x < RW(d); x++)
				for (uint32_t k = 0; k < bytes; k++)
					row[x * bytes + k] = (uint8_t)(raw >> (8 * k));
	}
	dst->MarkCPUWritten();
}

void FillGpu(Surface* dst, const RECT& d, uint32_t raw)
{
	uint8_t c[4];
	DecodeColor(dst->fmt, raw, c, dst->palette ? dst->palette->entries : nullptr);
	bool full = d.left == 0 && d.top == 0 && RW(d) == dst->w && RH(d) == dst->h;
	dst->PrepareTarget(full);
	if (full)
	{
		float col[4] = {c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, c[3] / 255.0f};
		gpu::CmdClear(dst->tex, nullptr, true, col, false, 0);
	}
	else
	{
		FFUniforms u;
		Setup2D(&u, dst->w, dst->h, FF_CLEAR | FF_HAS_DIFFUSE, false);
		gpu::Vertex v[4];
		RECT s = {0, 0, 1, 1};
		MakeQuad(v, d, s, 1, 1, c);
		gpu::DrawDesc dd;
		dd.target = dst->tex;
		dd.depth = dst->zbuf ? dst->zbuf->DepthTexture() : nullptr;
		dd.pipe.has_depth = dd.depth != nullptr;
		dd.pipe.cull = 1;
		dd.uniforms = &u;
		dd.viewport = {0, 0, (float)dst->w, (float)dst->h, 0, 1};
		dd.scissor[0] = d.left;
		dd.scissor[1] = d.top;
		dd.scissor[2] = RW(d);
		dd.scissor[3] = RH(d);
		gpu::CmdDraw(dd, v, 4, kQuadIndices, 6);
	}
	dst->MarkGPUWritten();
}

HRESULT GpuBlt(Surface* dst, const RECT& d, Surface* src, const RECT& s, bool keyed)
{
	bool full = d.left == 0 && d.top == 0 && RW(d) == dst->w && RH(d) == dst->h && !keyed;
	if (!src->SyncToGPU(false))
		return DDERR_GENERIC;
	if (!dst->PrepareTarget(full))
		return DDERR_GENERIC;
	FFUniforms u;
	Setup2D(&u, dst->w, dst->h, keyed ? FF_COLORKEY : 0, true);
	gpu::Vertex v[4];
	const uint8_t white[4] = {255, 255, 255, 255};
	MakeQuad(v, d, s, src->w, src->h, white);
	gpu::DrawDesc dd;
	dd.target = dst->tex;
	dd.depth = dst->zbuf ? dst->zbuf->DepthTexture() : nullptr;
	dd.pipe.has_depth = dd.depth != nullptr;
	dd.pipe.cull = 1; // D3DCULL_NONE
	dd.uniforms = &u;
	dd.tex[0] = src->tex;
	dd.sampler[0].mag = dd.sampler[0].min = 1; // point
	dd.sampler[0].addr_u = dd.sampler[0].addr_v = 3;
	dd.viewport = {0, 0, (float)dst->w, (float)dst->h, 0, 1};
	dd.scissor[0] = d.left;
	dd.scissor[1] = d.top;
	dd.scissor[2] = RW(d);
	dd.scissor[3] = RH(d);
	gpu::CmdDraw(dd, v, 4, kQuadIndices, 6);
	dst->MarkGPUWritten();
	return DD_OK;
}

HRESULT CpuBlt(Surface* dst, const RECT& d, Surface* src, const RECT& s, bool keyed)
{
	if (!src->SyncToCPU() || !dst->SyncToCPU())
		return DDERR_GENERIC;
	int dw = RW(d), dh = RH(d), sw = RW(s), sh = RH(s);
	bool same_fmt = dst->fmt == src->fmt;
	if (same_fmt && !keyed && dw == sw && dh == sh && !dst->fmt.IsDXT())
	{
		uint32_t bytes = (dst->fmt.bpp + 7) / 8;
		bool backwards = src == dst && d.top > s.top;
		for (int j = 0; j < dh; j++)
		{
			int jj = backwards ? dh - 1 - j : j;
			memmove(dst->mem + (size_t)(d.top + jj) * dst->pitch + (size_t)d.left * bytes,
			        src->mem + (size_t)(s.top + jj) * src->pitch + (size_t)s.left * bytes, (size_t)dw * bytes);
		}
		dst->MarkCPUWritten();
		return DD_OK;
	}
	if (same_fmt && !keyed && dst->fmt.IsDXT() && dst->w == src->w && dst->h == src->h && dw == dst->w && dh == dst->h &&
	    sw == src->w && sh == src->h)
	{
		memcpy(dst->mem, src->mem, std::min(dst->mem_bytes, src->mem_bytes));
		dst->MarkCPUWritten();
		return DD_OK;
	}
	if (src->fmt.IsZ() || dst->fmt.IsZ())
		return DDERR_UNSUPPORTED;

	// General path: decode the source rectangle (of a DXT surface too: the save game pictures are cut out of
	// a larger compressed texture), scale, optionally key, encode.
	std::vector<uint8_t> srgba((size_t)sw * sh * 4);
	src->DecodeToRGBA(s.left, s.top, sw, sh, srgba.data(), false);
	std::vector<uint8_t> smask;
	if (keyed && !src->fmt.IsDXT())
	{
		smask.resize((size_t)sw * sh);
		for (int j = 0; j < sh; j++)
			for (int i = 0; i < sw; i++)
				smask[(size_t)j * sw + i] = src->MatchesKey(ReadRaw(src->fmt, src->mem, src->pitch, s.left + i, s.top + j)) ? 0 : 1;
	}
	bool dxt_dst = dst->fmt.IsDXT();
	RECT region = d;
	if (dxt_dst)
		region = {0, 0, dst->w, dst->h};
	int rw = RW(region), rh = RH(region);
	std::vector<uint8_t> drgba((size_t)rw * rh * 4);
	if (dxt_dst || keyed)
		dst->DecodeToRGBA(region.left, region.top, rw, rh, drgba.data(), false);
	for (int j = 0; j < dh; j++)
	{
		int sy = (int)(((2ll * j + 1) * sh) / (2ll * dh));
		sy = std::min(sy, sh - 1);
		int oy = (d.top - region.top) + j;
		for (int i = 0; i < dw; i++)
		{
			int sx = (int)(((2ll * i + 1) * sw) / (2ll * dw));
			sx = std::min(sx, sw - 1);
			if (!smask.empty() && !smask[(size_t)sy * sw + sx])
				continue;
			int ox = (d.left - region.left) + i;
			memcpy(&drgba[((size_t)oy * rw + ox) * 4], &srgba[((size_t)sy * sw + sx) * 4], 4);
		}
	}
	EncodeRect(dst->fmt, dst->mem, dst->pitch, dst->w, dst->h, region.left, region.top, rw, rh, drgba.data(),
	           dst->palette ? dst->palette->entries : nullptr);
	dst->MarkCPUWritten();
	return DD_OK;
}

// `fx_dwddfx`-free core shared by Blt, BltFast and IDirect3DTexture2::Load.
HRESULT BltCore(Surface* dst, const RECT* drect, Surface* src, const RECT* srect, DWORD flags, DWORD fill_color)
{
	if (flags & (DDBLT_ROP | DDBLT_DDFX | DDBLT_KEYDEST | DDBLT_DEPTHFILL))
		BW1_UNIMPLEMENTED("IDirectDrawSurface7::Blt with ROP / FX / destination key / depth fill");
	if (dst->is_z)
		return DDERR_UNSUPPORTED;

	RECT d = drect ? *drect : RECT{0, 0, dst->w, dst->h};
	if (d.right <= d.left || d.bottom <= d.top)
		return DD_OK;

	if (flags & DDBLT_COLORFILL)
	{
		d.left = std::max<LONG>(d.left, 0);
		d.top = std::max<LONG>(d.top, 0);
		d.right = std::min<LONG>(d.right, dst->w);
		d.bottom = std::min<LONG>(d.bottom, dst->h);
		if (d.right <= d.left || d.bottom <= d.top)
			return DD_OK;
		if (dst->is_primary)
			return DD_OK; // the screen is only ever shown through a present
		if (dst->fmt.IsDXT())
			return DDERR_UNSUPPORTED;
		if (dst->IsRenderTarget())
			FillGpu(dst, d, fill_color);
		else
			FillCpu(dst, d, fill_color);
		return DD_OK;
	}

	if (!src)
		return DDERR_INVALIDPARAMS;
	RECT s = srect ? *srect : RECT{0, 0, src->w, src->h};
	if (s.left < 0 || s.top < 0 || s.right > src->w || s.bottom > src->h || s.right <= s.left || s.bottom <= s.top)
		return DDERR_INVALIDRECT;

	if (dst->is_primary)
		return PresentSurface(src, s);

	// Clip the destination to the surface, shrinking the source to match.
	int dw = RW(d), dh = RH(d), sw = RW(s), sh = RH(s);
	RECT cd = d, cs = s;
	if (d.left < 0)
	{
		cd.left = 0;
		cs.left = s.left + (int)(((int64_t)(0 - d.left) * sw) / dw);
	}
	if (d.top < 0)
	{
		cd.top = 0;
		cs.top = s.top + (int)(((int64_t)(0 - d.top) * sh) / dh);
	}
	if (d.right > dst->w)
	{
		cd.right = dst->w;
		cs.right = s.right - (int)(((int64_t)(d.right - dst->w) * sw) / dw);
	}
	if (d.bottom > dst->h)
	{
		cd.bottom = dst->h;
		cs.bottom = s.bottom - (int)(((int64_t)(d.bottom - dst->h) * sh) / dh);
	}
	if (cd.right <= cd.left || cd.bottom <= cd.top || cs.right <= cs.left || cs.bottom <= cs.top)
		return DD_OK;

	bool keyed = (flags & DDBLT_KEYSRC) && src->key_src_set;
	if (dst->IsRenderTarget() && src != dst && !src->is_z && !src->fmt.IsIndexed() && !dst->fmt.IsIndexed())
		return GpuBlt(dst, cd, src, cs, keyed);
	return CpuBlt(dst, cd, src, cs, keyed);
}

} // namespace

HRESULT Surface::Blt(LPRECT drect, LPDIRECTDRAWSURFACE7 s, LPRECT srect, DWORD flags, LPDDBLTFX fx)
{
	gpu::Guard g;
	return BltCore(this, drect, static_cast<Surface*>(s), srect, flags, fx ? fx->dwFillColor : 0);
}

HRESULT Surface::BltFast(DWORD x, DWORD y, LPDIRECTDRAWSURFACE7 s, LPRECT srect, DWORD trans)
{
	gpu::Guard g;
	Surface* src = static_cast<Surface*>(s);
	if (!src)
		return DDERR_INVALIDPARAMS;
	RECT sr = srect ? *srect : RECT{0, 0, src->w, src->h};
	RECT dr = {(LONG)x, (LONG)y, (LONG)x + RW(sr), (LONG)y + RH(sr)};
	DWORD flags = (trans & DDBLTFAST_SRCCOLORKEY) ? DDBLT_KEYSRC : 0;
	return BltCore(this, &dr, src, &sr, flags, 0);
}

HRESULT Surface::BltBatch(LPDDBLTBATCH, DWORD, DWORD) { BW1_UNIMPLEMENTED("IDirectDrawSurface7::BltBatch"); }

// --- Lock / Unlock ---------------------------------------------------------------------------------------

HRESULT Surface::Lock(LPRECT rect, LPDDSURFACEDESC2 desc, DWORD flags, HANDLE)
{
	gpu::Guard g;
	if (!desc)
		return DDERR_INVALIDPARAMS;
	if (locked)
		return DDERR_SURFACEBUSY;
	if (is_z)
		return LockZ(rect, desc, flags);
	if (!mem)
		return DDERR_UNSUPPORTED;
	if (!(flags & DDLOCK_DISCARDCONTENTS))
	{
		if (!SyncToCPU())
			return DDERR_SURFACELOST;
	}
	else
	{
		cpu_valid = true;
	}
	GetDesc(desc);
	desc->dwFlags |= DDSD_LPSURFACE;
	uint32_t bytes = (fmt.bpp + 7) / 8;
	size_t offset = 0;
	if (rect && !fmt.IsDXT())
	{
		if (rect->left < 0 || rect->top < 0 || rect->right > w || rect->bottom > h || rect->right <= rect->left ||
		    rect->bottom <= rect->top)
			return DDERR_INVALIDRECT;
		offset = (size_t)rect->top * pitch + (size_t)rect->left * bytes;
	}
	desc->lpSurface = mem + offset;
	locked = true;
	lock_readonly = (flags & DDLOCK_READONLY) != 0;
	return DD_OK;
}

// Z buffer lock: reads the depth texture back (D32 float, 0 near to 1 far) and converts it to the surface's
// integer format in `mem`. Writes through the lock are not copied back to the GPU.
HRESULT Surface::LockZ(LPRECT rect, LPDDSURFACEDESC2 desc, DWORD flags)
{
	uint32_t bytes = fmt.bpp / 8;
	if (!mem)
	{
		pitch = (int)(w * bytes);
		mem_bytes = (size_t)pitch * h;
		mem = AllocSurfaceMemory(mem_bytes);
		if (!mem)
			return DDERR_OUTOFMEMORY;
	}
	if (!(flags & DDLOCK_DISCARDCONTENTS))
	{
		// The sky samples depth to calculate sun visibility. Live play uses the
		// latest completed readback to avoid blocking on the GPU.
		auto convert = [](const void* data, size_t, void* user)
		{
			Surface* s = static_cast<Surface*>(user);
			uint32_t max = s->fmt.bpp == 16 ? 0xffffu : s->fmt.zbits >= 32 ? 0xffffffffu : (1u << s->fmt.zbits) - 1;
			ConvertDepth(static_cast<const float*>(data), s->mem, s->pitch, s->w, s->h, s->fmt.bpp / 8, max);
			s->z_valid = true;
		};
		// Without drawing nothing but the land is in front of the sun.
		if (!gpu::Lazy() && z_unseen)
			z_unseen = z_valid = false;
		if (!depth_tex || gpu::Lazy())
		{
			if (gpu::Lazy() && !z_unseen)
			{
				gpu::DownloadCancel(z_pending);
				z_pending = nullptr;
				z_unseen = true;
				z_valid = false;
			}
			if (!z_valid)
			{
				uint32_t max = fmt.bpp == 16 ? 0xffffu : fmt.zbits >= 32 ? 0xffffffffu : (1u << fmt.zbits) - 1;
				ConvertDepth(nullptr, mem, pitch, w, h, bytes, max);
				z_valid = true;
			}
		}
		else if (FrameReplay::Get())
		{
			// A replay must always observe the same frame's depth. Polling a
			// fence can reuse an older image depending on host GPU load.
			if (!gpu::DownloadMapped(depth_tex, w, h, convert, this))
				return DDERR_SURFACELOST;
		}
		else
		{
			if (z_pending && gpu::DownloadFinish(z_pending, false, convert, this) != 0)
				z_pending = nullptr;
			if (!z_valid)
			{
				// Nothing usable yet: wait for the queued readback, or make one.
				if (z_pending)
				{
					int r = gpu::DownloadFinish(z_pending, true, convert, this);
					(void)r;
					z_pending = nullptr;
				}
				else if (!gpu::DownloadMapped(depth_tex, w, h, convert, this))
					return DDERR_SURFACELOST;
				if (!z_valid)
					return DDERR_SURFACELOST;
			}
			if (!z_pending)
				z_pending = gpu::DownloadBegin(depth_tex, w, h);
		}
	}
	GetDesc(desc);
	desc->dwFlags |= DDSD_LPSURFACE | DDSD_PITCH;
	desc->lPitch = pitch;
	size_t offset = 0;
	if (rect)
	{
		if (rect->left < 0 || rect->top < 0 || rect->right > w || rect->bottom > h || rect->right <= rect->left ||
		    rect->bottom <= rect->top)
			return DDERR_INVALIDRECT;
		offset = (size_t)rect->top * pitch + (size_t)rect->left * bytes;
	}
	desc->lpSurface = mem + offset;
	locked = true;
	lock_readonly = true;
	return DD_OK;
}

HRESULT Surface::Unlock(LPRECT)
{
	gpu::Guard g;
	if (!locked)
		return DDERR_NOTLOCKED;
	locked = false;
	if (!lock_readonly)
	{
		MarkCPUWritten();
		uniqueness_++;
		// Writes to the primary surface go straight to the screen.
		if (is_primary)
			return PresentSurface(this, RECT{0, 0, w, h});
	}
	// Drydock presents the primary surface at each unlock, so a recording has a frame for this one too.
	else if (is_primary && FrameReplay::Get())
		return PresentSurface(this, RECT{0, 0, w, h});
	return DD_OK;
}

// --- Flip, attachments, misc ------------------------------------------------------------------------------

HRESULT Surface::Flip(LPDIRECTDRAWSURFACE7, DWORD)
{
	gpu::Guard g;
	if (!is_primary || !back)
		return DDERR_NOTFLIPPABLE;
	RECT all = {0, 0, back->w, back->h};
	HRESULT hr = PresentSurface(back, all);
	std::swap(mem, back->mem);
	std::swap(mem_bytes, back->mem_bytes);
	std::swap(tex, back->tex);
	std::swap(tex_rt, back->tex_rt);
	std::swap(cpu_valid, back->cpu_valid);
	std::swap(gpu_valid, back->gpu_valid);
	std::swap(pitch, back->pitch);
	return hr;
}

HRESULT Surface::GetAttachedSurface(LPDDSCAPS2 c, LPDIRECTDRAWSURFACE7* out)
{
	gpu::Guard g;
	*out = nullptr;
	if (c->dwCaps & DDSCAPS_BACKBUFFER)
	{
		if (!back)
			return DDERR_NOTFOUND;
		back->AddRef();
		*out = back;
		return DD_OK;
	}
	if (c->dwCaps & DDSCAPS_ZBUFFER)
	{
		if (!zbuf)
			return DDERR_NOTFOUND;
		zbuf->AddRef();
		*out = zbuf;
		return DD_OK;
	}
	return DDERR_NOTFOUND;
}

HRESULT Surface::AddAttachedSurface(LPDIRECTDRAWSURFACE7 s)
{
	gpu::Guard g;
	Surface* z = static_cast<Surface*>(s);
	if (!z)
		return DDERR_INVALIDPARAMS;
	if (!z->is_z)
		BW1_UNIMPLEMENTED("AddAttachedSurface of a non Z-buffer surface");
	if (zbuf)
		return DDERR_SURFACEALREADYATTACHED;
	z->AddRef();
	zbuf = z;
	return DD_OK;
}

HRESULT Surface::DeleteAttachedSurface(DWORD, LPDIRECTDRAWSURFACE7 s)
{
	gpu::Guard g;
	if (s && s == zbuf)
	{
		zbuf->Release();
		zbuf = nullptr;
		return DD_OK;
	}
	return DDERR_SURFACENOTATTACHED;
}

HRESULT Surface::AddOverlayDirtyRect(LPRECT) { BW1_UNIMPLEMENTED("IDirectDrawSurface7::AddOverlayDirtyRect"); }
HRESULT Surface::EnumAttachedSurfaces(LPVOID, LPDDENUMSURFACESCALLBACK7) { BW1_UNIMPLEMENTED("IDirectDrawSurface7::EnumAttachedSurfaces"); }
HRESULT Surface::EnumOverlayZOrders(DWORD, LPVOID, LPDDENUMSURFACESCALLBACK7) { BW1_UNIMPLEMENTED("IDirectDrawSurface7::EnumOverlayZOrders"); }
HRESULT Surface::GetBltStatus(DWORD) { return DD_OK; }
HRESULT Surface::GetCaps(LPDDSCAPS2 c)
{
	*c = caps;
	return DD_OK;
}
HRESULT Surface::GetClipper(LPDIRECTDRAWCLIPPER* out)
{
	if (!clipper)
		return DDERR_NOCLIPPERATTACHED;
	clipper->AddRef();
	*out = clipper;
	return DD_OK;
}
HRESULT Surface::GetColorKey(DWORD flags, LPDDCOLORKEY key)
{
	if ((flags & DDCKEY_SRCBLT) && key_src_set)
	{
		*key = key_src;
		return DD_OK;
	}
	if ((flags & DDCKEY_DESTBLT) && key_dst_set)
	{
		*key = key_dst;
		return DD_OK;
	}
	return DDERR_NOCOLORKEY;
}
HRESULT Surface::GetDC(HDC*) { return DDERR_UNSUPPORTED; }
HRESULT Surface::ReleaseDC(HDC) { return DDERR_UNSUPPORTED; }
HRESULT Surface::GetFlipStatus(DWORD) { return DD_OK; }
HRESULT Surface::GetOverlayPosition(LPLONG, LPLONG) { BW1_UNIMPLEMENTED("IDirectDrawSurface7::GetOverlayPosition"); }
HRESULT Surface::GetPalette(LPDIRECTDRAWPALETTE* out)
{
	if (!palette)
		return DDERR_NOPALETTEATTACHED;
	palette->AddRef();
	*out = palette;
	return DD_OK;
}
HRESULT Surface::GetPixelFormat(LPDDPIXELFORMAT pf)
{
	ToDDPF(fmt, pf);
	return DD_OK;
}
HRESULT Surface::GetSurfaceDesc(LPDDSURFACEDESC2 d)
{
	GetDesc(d);
	return DD_OK;
}
HRESULT Surface::Initialize(LPDIRECTDRAW, LPDDSURFACEDESC2) { return DDERR_ALREADYINITIALIZED; }
HRESULT Surface::IsLost() { return DD_OK; }
HRESULT Surface::Restore() { return DD_OK; }

HRESULT Surface::SetClipper(LPDIRECTDRAWCLIPPER c)
{
	gpu::Guard g;
	Clipper* n = static_cast<Clipper*>(c);
	if (n)
		n->AddRef();
	if (clipper)
		clipper->Release();
	clipper = n;
	return DD_OK;
}

HRESULT Surface::SetColorKey(DWORD flags, LPDDCOLORKEY key)
{
	gpu::Guard g;
	if (flags & DDCKEY_SRCBLT)
	{
		key_src_set = key != nullptr;
		if (key)
			key_src = *key;
		if (cpu_valid)
			gpu_valid = false;
	}
	if (flags & DDCKEY_DESTBLT)
	{
		key_dst_set = key != nullptr;
		if (key)
			key_dst = *key;
	}
	return DD_OK;
}

HRESULT Surface::SetOverlayPosition(LONG, LONG) { BW1_UNIMPLEMENTED("IDirectDrawSurface7::SetOverlayPosition"); }

HRESULT Surface::SetPalette(LPDIRECTDRAWPALETTE p)
{
	gpu::Guard g;
	Palette* n = static_cast<Palette*>(p);
	if (n)
		n->AddRef();
	if (palette)
		palette->Release();
	palette = n;
	if (cpu_valid)
		gpu_valid = false;
	return DD_OK;
}

HRESULT Surface::UpdateOverlay(LPRECT, LPDIRECTDRAWSURFACE7, LPRECT, DWORD, LPDDOVERLAYFX) { BW1_UNIMPLEMENTED("IDirectDrawSurface7::UpdateOverlay"); }
HRESULT Surface::UpdateOverlayDisplay(DWORD) { BW1_UNIMPLEMENTED("IDirectDrawSurface7::UpdateOverlayDisplay"); }
HRESULT Surface::UpdateOverlayZOrder(DWORD, LPDIRECTDRAWSURFACE7) { BW1_UNIMPLEMENTED("IDirectDrawSurface7::UpdateOverlayZOrder"); }

HRESULT Surface::GetDDInterface(LPVOID* out)
{
	dd->AddRef();
	*out = static_cast<IDirectDraw7*>(dd);
	return DD_OK;
}
HRESULT Surface::PageLock(DWORD) { return DD_OK; }
HRESULT Surface::PageUnlock(DWORD) { return DD_OK; }
HRESULT Surface::SetSurfaceDesc(LPDDSURFACEDESC2, DWORD) { BW1_UNIMPLEMENTED("IDirectDrawSurface7::SetSurfaceDesc"); }
HRESULT Surface::SetPrivateData(REFGUID, LPVOID, DWORD, DWORD) { BW1_UNIMPLEMENTED("IDirectDrawSurface7::SetPrivateData"); }
HRESULT Surface::GetPrivateData(REFGUID, LPVOID, LPDWORD) { BW1_UNIMPLEMENTED("IDirectDrawSurface7::GetPrivateData"); }
HRESULT Surface::FreePrivateData(REFGUID) { BW1_UNIMPLEMENTED("IDirectDrawSurface7::FreePrivateData"); }
HRESULT Surface::GetUniquenessValue(LPDWORD v)
{
	*v = uniqueness_;
	return DD_OK;
}
HRESULT Surface::ChangeUniquenessValue()
{
	uniqueness_++;
	return DD_OK;
}
HRESULT Surface::SetPriority(DWORD) { return DD_OK; }
HRESULT Surface::GetPriority(LPDWORD p)
{
	*p = 0;
	return DD_OK;
}
HRESULT Surface::SetLOD(DWORD) { return DD_OK; }
HRESULT Surface::GetLOD(LPDWORD l)
{
	*l = 0;
	return DD_OK;
}

// --- DirectDraw::CreateSurface -----------------------------------------------------------------------------

HRESULT DirectDraw::CreateSurface(LPDDSURFACEDESC2 desc, LPDIRECTDRAWSURFACE7* out, IUnknown*)
{
	gpu::Guard g;
	if (!desc || !out)
		return DDERR_INVALIDPARAMS;
	*out = nullptr;
	if (!gpu::Init())
		return DDERR_OUTOFVIDEOMEMORY;

	DWORD flags = desc->dwFlags;
	DDSCAPS2 caps = desc->ddsCaps;
	if (!(flags & DDSD_CAPS))
		return DDERR_INVALIDPARAMS;

	Surface* s = new Surface(this);
	s->caps = caps;
	s->desc_flags = flags;

	if (caps.dwCaps & DDSCAPS_PRIMARYSURFACE)
	{
		if (primary)
		{
			s->Release();
			return DDERR_PRIMARYSURFACEALREADYEXISTS;
		}
		s->is_primary = true;
		DisplaySize(&s->w, &s->h);
		s->fmt = DisplayFormat();
		if (!s->AllocMemory())
		{
			s->Release();
			return DDERR_OUTOFMEMORY;
		}
		bool chain = (caps.dwCaps & DDSCAPS_FLIP) && (flags & DDSD_BACKBUFFERCOUNT) && desc->dwBackBufferCount >= 1;
		if (chain)
		{
			Surface* b = new Surface(this);
			b->is_back = true;
			b->w = s->w;
			b->h = s->h;
			b->fmt = s->fmt;
			b->caps.dwCaps = DDSCAPS_BACKBUFFER | DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM |
			                 (caps.dwCaps & DDSCAPS_3DDEVICE) | DDSCAPS_FLIP;
			b->front = s;
			if (!b->AllocMemory())
			{
				b->Release();
				s->Release();
				return DDERR_OUTOFMEMORY;
			}
			s->back = b;
			if (desc->dwBackBufferCount > 1)
				LogF("flip chain with %u back buffers requested; only one is provided", desc->dwBackBufferCount);
		}
		primary = s;
		if (g_log_level)
			LogF("primary surface %dx%d %u bpp%s", s->w, s->h, s->fmt.bpp, chain ? " with flip chain" : "");
		*out = s;
		return DD_OK;
	}

	if (!(flags & DDSD_WIDTH) || !(flags & DDSD_HEIGHT) || desc->dwWidth == 0 || desc->dwHeight == 0)
	{
		s->Release();
		return DDERR_INVALIDPARAMS;
	}
	s->w = (int)desc->dwWidth;
	s->h = (int)desc->dwHeight;

	if (caps.dwCaps & DDSCAPS_ZBUFFER)
	{
		s->is_z = true;
		if (flags & DDSD_PIXELFORMAT)
			s->fmt = FromDDPF(desc->ddpfPixelFormat);
		else
			s->fmt = PixFmt::Depth(16);
		s->AllocMemory();
		*out = s;
		return DD_OK;
	}

	if (flags & DDSD_PIXELFORMAT)
		s->fmt = FromDDPF(desc->ddpfPixelFormat);
	else
		s->fmt = DisplayFormat();
	if (s->fmt.IsFourCC() && !s->fmt.IsDXT())
	{
		LogF("CreateSurface: unsupported FourCC %08x", s->fmt.fourcc);
		s->Release();
		return DDERR_INVALIDPIXELFORMAT;
	}
	if (!s->fmt.IsDXT() && (s->fmt.bpp == 0 || (s->fmt.bpp != 8 && s->fmt.bpp != 16 && s->fmt.bpp != 24 && s->fmt.bpp != 32)))
	{
		LogF("CreateSurface: unsupported pixel format (%u bpp, flags %x)", s->fmt.bpp, s->fmt.flags);
		s->Release();
		return DDERR_INVALIDPIXELFORMAT;
	}
	if ((flags & DDSD_MIPMAPCOUNT) && desc->dwMipMapCount > 1)
		LogF("CreateSurface: %u mip levels requested; only the top level is kept", desc->dwMipMapCount);
	if (flags & DDSD_MIPMAPCOUNT)
		s->mip_count = desc->dwMipMapCount;
	if (caps.dwCaps & DDSCAPS_3DDEVICE)
		s->force_rt = true;
	if ((flags & DDSD_CKSRCBLT))
	{
		s->key_src_set = true;
		s->key_src = desc->ddckCKSrcBlt;
	}
	if (!s->AllocMemory())
	{
		s->Release();
		return DDERR_OUTOFMEMORY;
	}
	if (g_log_level > 1)
		LogF("surface %dx%d bpp %u flags %x caps %x", s->w, s->h, s->fmt.bpp, s->fmt.flags, caps.dwCaps);
	*out = s;
	return DD_OK;
}

} // namespace bw1::dd
