// IDirect3D7, IDirect3DDevice7 and IDirect3DVertexBuffer7 on top of the GPU layer.
//
// Render and texture-stage state are kept as plain arrays (like the real runtime) and translated into the
// fixed-function uniform block (compat/shaders/ff_uniforms.h) plus a pipeline key at every draw.
#include "ddraw_impl.h"

#include "../shaders/ff_uniforms.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace bw1::dd
{

bool IsIID(REFIID a, const GUID& b);
bool IsIUnknown(REFIID a);

namespace
{

constexpr int kMaxStages = 8;
constexpr int kMaxTss = 32;
constexpr int kMaxXf = 32;

struct Mat
{
	float m[16];
};

const Mat kIdentity = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};

Mat MatMul(const Mat& a, const Mat& b)
{
	Mat r;
	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 4; j++)
		{
			float acc = 0;
			for (int k = 0; k < 4; k++)
				acc += a.m[i * 4 + k] * b.m[k * 4 + j];
			r.m[i * 4 + j] = acc;
		}
	return r;
}

// Inverse-transpose of the upper 3x3 (row-vector convention), as a 4x4.
Mat NormalMatrix(const Mat& mm)
{
	const float* m = mm.m;
	float a[9] = {m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10]};
	float det = a[0] * (a[4] * a[8] - a[5] * a[7]) - a[1] * (a[3] * a[8] - a[5] * a[6]) +
	            a[2] * (a[3] * a[7] - a[4] * a[6]);
	if (std::fabs(det) < 1e-20f)
		return kIdentity;
	float inv[9] = {
	    (a[4] * a[8] - a[5] * a[7]) / det, (a[2] * a[7] - a[1] * a[8]) / det, (a[1] * a[5] - a[2] * a[4]) / det,
	    (a[5] * a[6] - a[3] * a[8]) / det, (a[0] * a[8] - a[2] * a[6]) / det, (a[2] * a[3] - a[0] * a[5]) / det,
	    (a[3] * a[7] - a[4] * a[6]) / det, (a[1] * a[6] - a[0] * a[7]) / det, (a[0] * a[4] - a[1] * a[3]) / det,
	};
	return {{inv[0], inv[3], inv[6], 0, inv[1], inv[4], inv[7], 0, inv[2], inv[5], inv[8], 0, 0, 0, 0, 1}};
}

void XformPoint(const Mat& mm, const float p[3], float out[3])
{
	const float* m = mm.m;
	out[0] = p[0] * m[0] + p[1] * m[4] + p[2] * m[8] + m[12];
	out[1] = p[0] * m[1] + p[1] * m[5] + p[2] * m[9] + m[13];
	out[2] = p[0] * m[2] + p[1] * m[6] + p[2] * m[10] + m[14];
}

void XformDir(const Mat& mm, const float p[3], float out[3])
{
	const float* m = mm.m;
	float v[3] = {p[0] * m[0] + p[1] * m[4] + p[2] * m[8], p[0] * m[1] + p[1] * m[5] + p[2] * m[9],
	              p[0] * m[2] + p[1] * m[6] + p[2] * m[10]};
	float l = std::max(std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]), 1e-20f);
	out[0] = v[0] / l;
	out[1] = v[1] / l;
	out[2] = v[2] / l;
}

void ArgbF(uint32_t c, float out[4])
{
	out[0] = ((c >> 16) & 0xff) / 255.0f;
	out[1] = ((c >> 8) & 0xff) / 255.0f;
	out[2] = (c & 0xff) / 255.0f;
	out[3] = (c >> 24) / 255.0f;
}

float BitsToFloat(uint32_t v)
{
	float f;
	memcpy(&f, &v, 4);
	return f;
}

uint32_t FloatToBits(float f)
{
	uint32_t v;
	memcpy(&v, &f, 4);
	return v;
}

// --- FVF decoding -----------------------------------------------------------------------------------

uint32_t PosBytes(uint32_t fvf)
{
	switch (fvf & 0xe)
	{
	case 0x2: return 12;
	case 0x4: return 16;
	case 0x6: return 16;
	case 0x8: return 20;
	case 0xa: return 24;
	case 0xc: return 28;
	case 0xe: return 32;
	default: return 0;
	}
}

uint32_t TexBytes(uint32_t fvf, uint32_t i)
{
	switch ((fvf >> (16 + 2 * i)) & 3)
	{
	case 0: return 8;
	case 1: return 12;
	case 2: return 16;
	default: return 4;
	}
}

uint32_t FvfStride(uint32_t fvf)
{
	uint32_t n = PosBytes(fvf);
	if (!n)
		return 0;
	if (fvf & 0x10)
		n += 12;
	if (fvf & 0x20)
		n += 4;
	if (fvf & 0x40)
		n += 4;
	if (fvf & 0x80)
		n += 4;
	uint32_t tex = std::min<uint32_t>((fvf >> 8) & 0xf, 8);
	for (uint32_t i = 0; i < tex; i++)
		n += TexBytes(fvf, i);
	return n;
}

inline void ColorRGBA(uint32_t c, uint8_t out[4])
{
	out[0] = (uint8_t)(c >> 16);
	out[1] = (uint8_t)(c >> 8);
	out[2] = (uint8_t)c;
	out[3] = (uint8_t)(c >> 24);
}

void ReadVertices(const uint8_t* base, uint32_t fvf, uint32_t first, uint32_t count, std::vector<gpu::Vertex>& out)
{
	uint32_t stride = FvfStride(fvf);
	bool rhw = (fvf & 0xe) == 0x4;
	uint32_t off_normal = 0, off_diffuse = 0, off_specular = 0, off_tex0 = 0, off_tex1 = 0;
	uint32_t o = PosBytes(fvf);
	if (fvf & 0x10)
	{
		off_normal = o;
		o += 12;
	}
	if (fvf & 0x20)
		o += 4;
	if (fvf & 0x40)
	{
		off_diffuse = o;
		o += 4;
	}
	if (fvf & 0x80)
	{
		off_specular = o;
		o += 4;
	}
	uint32_t ntex = std::min<uint32_t>((fvf >> 8) & 0xf, 8);
	for (uint32_t i = 0; i < ntex; i++)
	{
		if (i == 0)
			off_tex0 = o;
		if (i == 1)
			off_tex1 = o;
		o += TexBytes(fvf, i);
	}
	out.resize(count);
	for (uint32_t i = 0; i < count; i++)
	{
		const uint8_t* p = base + (size_t)(first + i) * stride;
		gpu::Vertex& v = out[i];
		memset(&v, 0, sizeof(v));
		const float* f = (const float*)p;
		v.pos[0] = f[0];
		v.pos[1] = f[1];
		v.pos[2] = f[2];
		v.pos[3] = rhw ? f[3] : 1.0f;
		if (off_normal)
			memcpy(v.normal, p + off_normal, 12);
		if (off_diffuse)
		{
			uint32_t c;
			memcpy(&c, p + off_diffuse, 4);
			ColorRGBA(c, v.diffuse);
		}
		else
		{
			memset(v.diffuse, 255, 4);
		}
		if (off_specular)
		{
			uint32_t c;
			memcpy(&c, p + off_specular, 4);
			ColorRGBA(c, v.specular);
		}
		if (ntex >= 1)
			memcpy(v.uv0, p + off_tex0, 8);
		if (ntex >= 2)
			memcpy(v.uv1, p + off_tex1, 8);
	}
}

// Converts a primitive type into a list topology; `idx` receives list indices.
bool PrimitiveIndices(uint32_t prim, uint32_t n, const uint16_t* indices, gpu::Topology* topo,
                      std::vector<uint32_t>& out)
{
	auto at = [&](uint32_t i) -> uint32_t { return indices ? indices[i] : i; };
	out.clear();
	switch (prim)
	{
	case D3DPT_POINTLIST:
		for (uint32_t i = 0; i < n; i++)
			out.push_back(at(i));
		*topo = gpu::TOPO_POINTS;
		return true;
	case D3DPT_LINELIST:
		for (uint32_t i = 0; i + 1 < n; i += 2)
		{
			out.push_back(at(i));
			out.push_back(at(i + 1));
		}
		*topo = gpu::TOPO_LINES;
		return true;
	case D3DPT_LINESTRIP:
		for (uint32_t i = 1; i < n; i++)
		{
			out.push_back(at(i - 1));
			out.push_back(at(i));
		}
		*topo = gpu::TOPO_LINES;
		return true;
	case D3DPT_TRIANGLELIST:
		for (uint32_t i = 0; i + 2 < n; i += 3)
		{
			out.push_back(at(i));
			out.push_back(at(i + 1));
			out.push_back(at(i + 2));
		}
		*topo = gpu::TOPO_TRIANGLES;
		return true;
	case D3DPT_TRIANGLESTRIP:
		for (uint32_t i = 2; i < n; i++)
		{
			if (i % 2 == 0)
			{
				out.push_back(at(i - 2));
				out.push_back(at(i - 1));
				out.push_back(at(i));
			}
			else
			{
				out.push_back(at(i - 2));
				out.push_back(at(i));
				out.push_back(at(i - 1));
			}
		}
		*topo = gpu::TOPO_TRIANGLES;
		return true;
	case D3DPT_TRIANGLEFAN:
		for (uint32_t i = 2; i < n; i++)
		{
			out.push_back(at(i - 1));
			out.push_back(at(i));
			out.push_back(at(0));
		}
		*topo = gpu::TOPO_TRIANGLES;
		return true;
	default: return false;
	}
}

// --- state blocks ------------------------------------------------------------------------------------

struct StateBlock
{
	std::map<uint32_t, uint32_t> rs;
	std::map<uint32_t, uint32_t> tss; // stage << 8 | type
	std::map<uint32_t, Surface*> tex;
	std::map<uint32_t, Mat> xf;
	bool has_vp = false;
	D3DVIEWPORT7 vp = {};
	bool has_mat = false;
	D3DMATERIAL7 mat = {};
	std::map<uint32_t, D3DLIGHT7> lights;
	std::map<uint32_t, bool> light_enable;
	~StateBlock()
	{
		for (auto& t : tex)
			if (t.second)
				t.second->Release();
	}
};

struct LightSlot
{
	D3DLIGHT7 l = {};
	bool enabled = false;
};

} // namespace

void FillDeviceDesc(D3DDEVICEDESC7* d, const GUID& kind)
{
	memset(d, 0, sizeof(*d));
	bool tnl = IsIID(kind, IID_IDirect3DTnLHalDevice);
	d->dwDevCaps = 0x1 | 0x10 | 0x20 | 0x40 | 0x80 | 0x200 | 0x400 | 0x800 | 0x2000 | 0x8000 | 0x80000;
	if (tnl)
		d->dwDevCaps |= 0x10000; // D3DDEVCAPS_HWTRANSFORMANDLIGHT
	D3DPRIMCAPS* caps[2] = {&d->dpcLineCaps, &d->dpcTriCaps};
	for (D3DPRIMCAPS* c : caps)
	{
		c->dwSize = sizeof(D3DPRIMCAPS);
		c->dwMiscCaps = 0x2 | 0x10 | 0x20 | 0x40;
		c->dwRasterCaps = 0x1 | 0x10 | 0x20 | 0x80 | 0x100 | 0x4000 | 0x10000 | 0x100000 | 0x200000;
		c->dwZCmpCaps = 0xff;
		c->dwSrcBlendCaps = 0x1fff;
		c->dwDestBlendCaps = 0x1fff;
		c->dwAlphaCmpCaps = 0xff;
		c->dwShadeCaps = 0x2 | 0x8 | 0x200 | 0x1000 | 0x4000 | 0x80000;
		c->dwTextureCaps = 0x1 | 0x4 | 0x8 | 0x80 | 0x1000;
		c->dwTextureFilterCaps = 0x303033f;
		c->dwTextureBlendCaps = 0xff;
		c->dwTextureAddressCaps = 0x1 | 0x2 | 0x4 | 0x10;
	}
	d->dwDeviceRenderBitDepth = 0x400 | 0x100; // 16, 32
	d->dwDeviceZBufferBitDepth = 0x400 | 0x200 | 0x100;
	d->dwMaxBufferSize = 0;
	d->dwMaxVertexCount = 65534;
	d->dwMinTextureWidth = 1;
	d->dwMinTextureHeight = 1;
	d->dwMaxTextureWidth = 2048;
	d->dwMaxTextureHeight = 2048;
	d->dwMaxTextureRepeat = 8192;
	d->dwMaxTextureAspectRatio = 2048;
	d->dwMaxAnisotropy = 1;
	d->dvGuardBandLeft = -8192.0f;
	d->dvGuardBandTop = -8192.0f;
	d->dvGuardBandRight = 8192.0f;
	d->dvGuardBandBottom = 8192.0f;
	d->dvExtentsAdjust = 0;
	d->dwStencilCaps = 0;
	d->dwFVFCaps = 0x8 | 0x80000; // 8 texture coordinate sets, DONOTSTRIPELEMENTS
	// D3DTOP_DISABLE(1) .. DOTPRODUCT3(24) except BUMPENVMAP(22, 23) and PREMODULATE(17).
	d->dwTextureOpCaps = 0x1fffff | 0x800000;
	d->wMaxTextureBlendStages = 2;
	d->wMaxSimultaneousTextures = 2;
	d->dwMaxActiveLights = tnl ? 8 : 0;
	d->dvMaxVertexW = 1e10f;
	d->deviceGUID = kind;
	d->wMaxUserClipPlanes = 0;
	d->wMaxVertexBlendMatrices = 0;
	d->dwVertexProcessingCaps = tnl ? 0x3e : 0;
}

// --- VertexBuffer ------------------------------------------------------------------------------------

HRESULT VertexBuffer::QueryInterface(REFIID riid, LPVOID* ppv)
{
	if (IsIUnknown(riid) || IsIID(riid, IID_IDirect3DVertexBuffer7))
	{
		AddRef();
		*ppv = static_cast<IDirect3DVertexBuffer7*>(this);
		return S_OK;
	}
	*ppv = nullptr;
	return E_NOINTERFACE;
}

ULONG VertexBuffer::Release()
{
	gpu::Guard g;
	ULONG r = --refs;
	if (!r)
		delete this;
	return r;
}

HRESULT VertexBuffer::GetVertexBufferDesc(LPD3DVERTEXBUFFERDESC d)
{
	*d = desc;
	return D3D_OK;
}

HRESULT VertexBuffer::Lock(DWORD, LPVOID* data, LPDWORD size)
{
	if (locked)
		return D3DERR_VERTEXBUFFERLOCKED;
	locked = true;
	*data = this->data.data();
	if (size)
		*size = (DWORD)this->data.size();
	return D3D_OK;
}

HRESULT VertexBuffer::Unlock()
{
	locked = false;
	return D3D_OK;
}

HRESULT VertexBuffer::Optimize(LPDIRECT3DDEVICE7, DWORD) { return D3D_OK; }

HRESULT VertexBuffer::ProcessVertices(DWORD, DWORD, DWORD, LPDIRECT3DVERTEXBUFFER7, DWORD, LPDIRECT3DDEVICE7, DWORD)
{
	BW1_UNIMPLEMENTED("IDirect3DVertexBuffer7::ProcessVertices");
}

// --- Direct3D ---------------------------------------------------------------------------------------

HRESULT Direct3D::QueryInterface(REFIID riid, LPVOID* ppv)
{
	if (IsIUnknown(riid) || IsIID(riid, IID_IDirect3D7))
	{
		AddRef();
		*ppv = static_cast<IDirect3D7*>(this);
		return S_OK;
	}
	return dd->QueryInterface(riid, ppv);
}

ULONG Direct3D::Release()
{
	gpu::Guard g;
	ULONG r = --refs;
	if (!r)
		delete this;
	return r;
}

HRESULT Direct3D::EnumDevices(LPD3DENUMDEVICESCALLBACK7 cb, LPVOID ctx)
{
	struct Item
	{
		const char* desc;
		const char* name;
		const GUID* kind;
	};
	const Item items[] = {
	    {"Direct3D HAL", "Direct3D HAL", &IID_IDirect3DHALDevice},
	    {"Direct3D T&L HAL", "Direct3D T&L HAL", &IID_IDirect3DTnLHalDevice},
	};
	for (const Item& it : items)
	{
		D3DDEVICEDESC7 d;
		FillDeviceDesc(&d, *it.kind);
		char desc[64], name[64];
		strcpy(desc, it.desc);
		strcpy(name, it.name);
		if (cb(desc, name, &d, ctx) == DDENUMRET_CANCEL)
			break;
	}
	return D3D_OK;
}

HRESULT Direct3D::CreateVertexBuffer(LPD3DVERTEXBUFFERDESC d, LPDIRECT3DVERTEXBUFFER7* out, DWORD)
{
	gpu::Guard g;
	uint32_t stride = FvfStride(d->dwFVF);
	if (!stride)
		return D3DERR_INVALIDVERTEXFORMAT;
	VertexBuffer* vb = new VertexBuffer(dd);
	vb->desc = *d;
	vb->desc.dwSize = sizeof(D3DVERTEXBUFFERDESC);
	vb->data.assign((size_t)stride * d->dwNumVertices, 0);
	*out = vb;
	return D3D_OK;
}

HRESULT Direct3D::EnumZBufferFormats(REFCLSID, LPD3DENUMPIXELFORMATSCALLBACK cb, LPVOID ctx)
{
	PixFmt fmts[2] = {PixFmt::Depth(16), PixFmt::Depth(32)};
	for (int i = 0; i < 2; i++)
	{
		DDPIXELFORMAT pf;
		ToDDPF(fmts[i], &pf);
		if (i == 1)
		{
			// 24-bit depth in a 32-bit container, no stencil.
			pf.dwZBufferBitDepth = 32;
			pf.dwZBitMask = 0x00ffffff;
		}
		if (cb(&pf, ctx) == DDENUMRET_CANCEL)
			break;
	}
	return D3D_OK;
}

HRESULT Direct3D::EvictManagedTextures() { return D3D_OK; }

// --- Device -----------------------------------------------------------------------------------------

class Device final : public IDirect3DDevice7
{
public:
	Device(Direct3D* d3d_, Surface* target_, const GUID& kind_) : d3d(d3d_), target(target_), kind(kind_)
	{
		d3d->AddRef();
		target->AddRef();
		memset(rs, 0, sizeof(rs));
		memset(tss, 0, sizeof(tss));
		memset(tex, 0, sizeof(tex));
		for (auto& m : xf)
			m = kIdentity;
		memset(&material, 0, sizeof(material));
		ResetStates();
		SetDefaultViewport();
	}
	~Device()
	{
		for (auto& t : tex)
			if (t)
				t->Release();
		for (auto& b : blocks)
			delete b.second;
		delete recording;
		if (d3d->dd->device == this)
			d3d->dd->device = nullptr;
		target->Release();
		d3d->Release();
	}

	ULONG refs = 1;
	Direct3D* d3d;
	Surface* target;
	GUID kind;

	uint32_t rs[256];
	uint32_t tss[kMaxStages][kMaxTss];
	Surface* tex[kMaxStages];
	Mat xf[kMaxXf];
	D3DVIEWPORT7 vp = {};
	D3DMATERIAL7 material;
	std::map<uint32_t, LightSlot> lights;
	StateBlock* recording = nullptr;
	std::map<DWORD, StateBlock*> blocks;
	DWORD next_block = 1;
	bool in_scene = false;
	std::vector<gpu::Vertex> vtx_scratch;
	std::vector<uint32_t> idx_scratch;

	void ResetStates()
	{
		rs[D3DRENDERSTATE_ZENABLE] = target->zbuf ? 1 : 0;
		rs[D3DRENDERSTATE_FILLMODE] = 3;
		rs[D3DRENDERSTATE_SHADEMODE] = 2;
		rs[D3DRENDERSTATE_ZWRITEENABLE] = 1;
		rs[D3DRENDERSTATE_LASTPIXEL] = 1;
		rs[D3DRENDERSTATE_SRCBLEND] = 2;
		rs[D3DRENDERSTATE_DESTBLEND] = 1;
		rs[D3DRENDERSTATE_CULLMODE] = 3;
		rs[D3DRENDERSTATE_ZFUNC] = 4;
		rs[D3DRENDERSTATE_ALPHAFUNC] = 8;
		rs[D3DRENDERSTATE_FOGSTART] = FloatToBits(0.0f);
		rs[D3DRENDERSTATE_FOGEND] = FloatToBits(1.0f);
		rs[D3DRENDERSTATE_FOGDENSITY] = FloatToBits(1.0f);
		rs[56] = 8;
		rs[53] = rs[54] = rs[55] = 1;
		rs[58] = rs[59] = 0xffffffffu;
		rs[D3DRENDERSTATE_TEXTUREFACTOR] = 0xffffffffu;
		rs[D3DRENDERSTATE_CLIPPING] = 1;
		rs[D3DRENDERSTATE_LIGHTING] = 1;
		rs[D3DRENDERSTATE_COLORVERTEX] = 1;
		rs[D3DRENDERSTATE_LOCALVIEWER] = 1;
		rs[D3DRENDERSTATE_DIFFUSEMATERIALSOURCE] = 1;
		rs[D3DRENDERSTATE_SPECULARMATERIALSOURCE] = 2;
		for (int i = 0; i < kMaxStages; i++)
		{
			uint32_t* t = tss[i];
			t[1] = i == 0 ? 4 : 1;
			t[2] = 2;
			t[3] = 1;
			t[4] = i == 0 ? 2 : 1;
			t[5] = 2;
			t[6] = 1;
			t[11] = i;
			t[12] = 1;
			t[13] = 1;
			t[14] = 1;
			t[16] = 1;
			t[17] = 1;
			t[18] = 1;
			t[21] = 1;
		}
	}

	void SetDefaultViewport()
	{
		vp.dwX = 0;
		vp.dwY = 0;
		vp.dwWidth = target->w;
		vp.dwHeight = target->h;
		vp.dvMinZ = 0.0f;
		vp.dvMaxZ = 1.0f;
	}

	// ---- IUnknown
	STDMETHOD(QueryInterface)(REFIID riid, LPVOID* ppv) override
	{
		if (IsIUnknown(riid) || IsIID(riid, IID_IDirect3DDevice7))
		{
			AddRef();
			*ppv = static_cast<IDirect3DDevice7*>(this);
			return S_OK;
		}
		*ppv = nullptr;
		return E_NOINTERFACE;
	}
	STDMETHOD_(ULONG, AddRef)() override { return ++refs; }
	STDMETHOD_(ULONG, Release)() override
	{
		gpu::Guard g;
		ULONG r = --refs;
		if (!r)
			delete this;
		return r;
	}

	// ---- caps
	STDMETHOD(GetCaps)(LPD3DDEVICEDESC7 d) override
	{
		FillDeviceDesc(d, kind);
		return D3D_OK;
	}
	STDMETHOD(EnumTextureFormats)(LPD3DENUMPIXELFORMATSCALLBACK cb, LPVOID ctx) override
	{
		PixFmt fmts[] = {PixFmt::Argb4444(), PixFmt::Rgb565(),   PixFmt::Xrgb1555(),         PixFmt::Argb1555(),
		                 PixFmt::Argb8888(), PixFmt::Dxt(PixFmt::kDXT1), PixFmt::Dxt(PixFmt::kDXT3)};
		for (const PixFmt& f : fmts)
		{
			DDPIXELFORMAT pf;
			ToDDPF(f, &pf);
			if (cb(&pf, ctx) == DDENUMRET_CANCEL)
				break;
		}
		return D3D_OK;
	}
	STDMETHOD(BeginScene)() override
	{
		in_scene = true;
		return D3D_OK;
	}
	STDMETHOD(EndScene)() override
	{
		in_scene = false;
		return D3D_OK;
	}
	STDMETHOD(GetDirect3D)(LPDIRECT3D7* out) override
	{
		d3d->AddRef();
		*out = d3d;
		return D3D_OK;
	}
	STDMETHOD(SetRenderTarget)(LPDIRECTDRAWSURFACE7 s, DWORD) override
	{
		gpu::Guard g;
		Surface* n = static_cast<Surface*>(s);
		if (!n)
			return DDERR_INVALIDPARAMS;
		n->force_rt = true;
		n->AddRef();
		target->Release();
		target = n;
		SetDefaultViewport();
		return D3D_OK;
	}
	STDMETHOD(GetRenderTarget)(LPDIRECTDRAWSURFACE7* out) override
	{
		target->AddRef();
		*out = target;
		return D3D_OK;
	}

	// ---- clear
	STDMETHOD(Clear)(DWORD count, LPD3DRECT rects, DWORD flags, D3DCOLOR color, D3DVALUE z, DWORD) override
	{
		gpu::Guard g;
		std::vector<RECT> list;
		RECT vpr = {(LONG)vp.dwX, (LONG)vp.dwY, (LONG)(vp.dwX + vp.dwWidth), (LONG)(vp.dwY + vp.dwHeight)};
		vpr.left = std::max<LONG>(vpr.left, 0);
		vpr.top = std::max<LONG>(vpr.top, 0);
		vpr.right = std::min<LONG>(vpr.right, target->w);
		vpr.bottom = std::min<LONG>(vpr.bottom, target->h);
		if (count == 0 || !rects)
		{
			list.push_back(vpr);
		}
		else
		{
			for (DWORD i = 0; i < count && i < 256; i++)
			{
				RECT r = {rects[i].x1, rects[i].y1, rects[i].x2, rects[i].y2};
				r.left = std::max(r.left, vpr.left);
				r.top = std::max(r.top, vpr.top);
				r.right = std::min(r.right, vpr.right);
				r.bottom = std::min(r.bottom, vpr.bottom);
				list.push_back(r);
			}
		}
		bool do_color = (flags & D3DCLEAR_TARGET) != 0;
		SDL_GPUTexture* depth = (flags & D3DCLEAR_ZBUFFER) && target->zbuf ? target->zbuf->DepthTexture() : nullptr;
		if (!do_color && !depth)
			return D3D_OK;
		uint8_t c8[4];
		ColorRGBA(color, c8);
		float cf[4] = {c8[0] / 255.0f, c8[1] / 255.0f, c8[2] / 255.0f, c8[3] / 255.0f};
		for (const RECT& r : list)
		{
			if (r.right <= r.left || r.bottom <= r.top)
				continue;
			bool full = r.left == 0 && r.top == 0 && r.right == target->w && r.bottom == target->h;
			if (!target->PrepareTarget(full && do_color))
				return DDERR_GENERIC;
			if (full)
			{
				gpu::CmdClear(target->tex, depth, do_color, cf, depth != nullptr, z);
			}
			else
			{
				FFUniforms u;
				memset(&u, 0, sizeof(u));
				for (int k = 0; k < 16; k += 5)
					u.world[k] = u.view[k] = u.proj[k] = u.normal_mat[k] = 1.0f;
				u.rt[0] = u.rt[2] = (float)target->w;
				u.rt[1] = u.rt[3] = (float)target->h;
				u.flags[0] = FF_PRETRANSFORMED | FF_CLEAR | FF_HAS_DIFFUSE;
				gpu::Vertex v[4];
				float xs[4] = {r.left - 0.5f, r.right - 0.5f, r.right - 0.5f, r.left - 0.5f};
				float ys[4] = {r.top - 0.5f, r.top - 0.5f, r.bottom - 0.5f, r.bottom - 0.5f};
				for (int i = 0; i < 4; i++)
				{
					memset(&v[i], 0, sizeof(gpu::Vertex));
					v[i].pos[0] = xs[i];
					v[i].pos[1] = ys[i];
					v[i].pos[2] = z;
					v[i].pos[3] = 1.0f;
					memcpy(v[i].diffuse, c8, 4);
				}
				static const uint32_t idx[6] = {0, 1, 2, 0, 2, 3};
				gpu::DrawDesc dd;
				dd.target = target->tex;
				SDL_GPUTexture* dtex = target->zbuf ? target->zbuf->DepthTexture() : nullptr;
				dd.depth = dtex;
				dd.pipe.has_depth = dtex != nullptr;
				dd.pipe.depth_test = dtex != nullptr;
				dd.pipe.depth_func = 8;
				dd.pipe.depth_write = depth != nullptr;
				dd.pipe.color_write = do_color;
				dd.pipe.cull = 1;
				dd.uniforms = &u;
				dd.viewport = {0, 0, (float)target->w, (float)target->h, 0, 1};
				dd.scissor[0] = r.left;
				dd.scissor[1] = r.top;
				dd.scissor[2] = r.right - r.left;
				dd.scissor[3] = r.bottom - r.top;
				gpu::CmdDraw(dd, v, 4, idx, 6);
			}
			target->MarkGPUWritten();
		}
		return D3D_OK;
	}

	// ---- transforms
	STDMETHOD(SetTransform)(D3DTRANSFORMSTATETYPE type, LPD3DMATRIX m) override
	{
		if ((uint32_t)type >= kMaxXf || !m)
			return DDERR_INVALIDPARAMS;
		Mat mm;
		memcpy(mm.m, m, 64);
		if (recording)
			recording->xf[(uint32_t)type] = mm;
		else
			xf[(uint32_t)type] = mm;
		return D3D_OK;
	}
	STDMETHOD(GetTransform)(D3DTRANSFORMSTATETYPE type, LPD3DMATRIX m) override
	{
		if ((uint32_t)type >= kMaxXf || !m)
			return DDERR_INVALIDPARAMS;
		memcpy(m, xf[(uint32_t)type].m, 64);
		return D3D_OK;
	}
	STDMETHOD(MultiplyTransform)(D3DTRANSFORMSTATETYPE type, LPD3DMATRIX m) override
	{
		if ((uint32_t)type >= kMaxXf || !m)
			return DDERR_INVALIDPARAMS;
		Mat mm;
		memcpy(mm.m, m, 64);
		xf[(uint32_t)type] = MatMul(mm, xf[(uint32_t)type]);
		return D3D_OK;
	}
	STDMETHOD(SetViewport)(LPD3DVIEWPORT7 v) override
	{
		if (!v)
			return DDERR_INVALIDPARAMS;
		if (recording)
		{
			recording->has_vp = true;
			recording->vp = *v;
		}
		else
		{
			vp = *v;
		}
		return D3D_OK;
	}
	STDMETHOD(GetViewport)(LPD3DVIEWPORT7 v) override
	{
		*v = vp;
		return D3D_OK;
	}
	STDMETHOD(SetMaterial)(LPD3DMATERIAL7 m) override
	{
		if (!m)
			return DDERR_INVALIDPARAMS;
		if (recording)
		{
			recording->has_mat = true;
			recording->mat = *m;
		}
		else
		{
			material = *m;
		}
		return D3D_OK;
	}
	STDMETHOD(GetMaterial)(LPD3DMATERIAL7 m) override
	{
		*m = material;
		return D3D_OK;
	}
	STDMETHOD(SetLight)(DWORD idx, LPD3DLIGHT7 l) override
	{
		if (!l || l->dltType < D3DLIGHT_POINT || l->dltType > D3DLIGHT_DIRECTIONAL)
			return DDERR_INVALIDPARAMS;
		if (recording)
			recording->lights[idx] = *l;
		else
			lights[idx].l = *l;
		return D3D_OK;
	}
	STDMETHOD(GetLight)(DWORD idx, LPD3DLIGHT7 l) override
	{
		auto it = lights.find(idx);
		if (it == lights.end())
			return DDERR_INVALIDPARAMS;
		*l = it->second.l;
		return D3D_OK;
	}
	STDMETHOD(LightEnable)(DWORD idx, BOOL enable) override
	{
		if (recording)
		{
			recording->light_enable[idx] = enable != 0;
			return D3D_OK;
		}
		auto it = lights.find(idx);
		if (it == lights.end())
		{
			// Enabling a light that was never set creates a default directional light.
			LightSlot s;
			s.l.dltType = D3DLIGHT_DIRECTIONAL;
			s.l.dcvDiffuse.r = s.l.dcvDiffuse.g = s.l.dcvDiffuse.b = s.l.dcvDiffuse.a = 1.0f;
			s.l.dvDirection.z = 1.0f;
			s.l.dvRange = 1e30f;
			it = lights.emplace(idx, s).first;
		}
		it->second.enabled = enable != 0;
		return D3D_OK;
	}
	STDMETHOD(GetLightEnable)(DWORD idx, BOOL* enabled) override
	{
		auto it = lights.find(idx);
		if (it == lights.end())
			return DDERR_INVALIDPARAMS;
		*enabled = it->second.enabled;
		return D3D_OK;
	}

	// ---- render state
	STDMETHOD(SetRenderState)(D3DRENDERSTATETYPE type, DWORD v) override
	{
		uint32_t t = (uint32_t)type;
		if (t >= 256)
			return DDERR_INVALIDPARAMS;
		if (t == D3DRENDERSTATE_FILLMODE && v == 1)
			NoteOnce("point fill mode");
		if (t == D3DRENDERSTATE_STENCILENABLE && v)
			NoteOnce("stencil buffering");
		if (recording)
			recording->rs[t] = v;
		else
			rs[t] = v;
		return D3D_OK;
	}
	STDMETHOD(GetRenderState)(D3DRENDERSTATETYPE type, LPDWORD v) override
	{
		if ((uint32_t)type >= 256)
			return DDERR_INVALIDPARAMS;
		*v = rs[(uint32_t)type];
		return D3D_OK;
	}
	using IDirect3DDevice7::GetRenderState;
	using IDirect3DDevice7::GetTextureStageState;
	using IDirect3DDevice7::ValidateDevice;
	using IDirect3DDevice7::EndStateBlock;

	// ---- state blocks
	STDMETHOD(BeginStateBlock)() override
	{
		if (recording)
			return D3DERR_INBEGIN;
		recording = new StateBlock();
		return D3D_OK;
	}
	STDMETHOD(EndStateBlock)(LPDWORD handle) override
	{
		if (!recording)
			return D3DERR_NOTINBEGIN;
		DWORD h = next_block++;
		blocks[h] = recording;
		recording = nullptr;
		*handle = h;
		return D3D_OK;
	}
	void ApplyBlock(const StateBlock& b)
	{
		for (auto& p : b.rs)
			rs[p.first] = p.second;
		for (auto& p : b.tss)
			tss[p.first >> 8][p.first & 0xff] = p.second;
		for (auto& p : b.tex)
			SetTextureImpl(p.first, p.second);
		for (auto& p : b.xf)
			xf[p.first] = p.second;
		if (b.has_vp)
			vp = b.vp;
		if (b.has_mat)
			material = b.mat;
		for (auto& p : b.lights)
			lights[p.first].l = p.second;
		for (auto& p : b.light_enable)
		{
			auto it = lights.find(p.first);
			if (it != lights.end())
				it->second.enabled = p.second;
		}
	}
	void CaptureInto(StateBlock& b, bool everything)
	{
		if (everything)
		{
			for (uint32_t i = 0; i < 256; i++)
				b.rs[i] = rs[i];
			for (uint32_t s = 0; s < kMaxStages; s++)
				for (uint32_t t = 0; t < kMaxTss; t++)
					b.tss[s << 8 | t] = tss[s][t];
			for (uint32_t s = 0; s < kMaxStages; s++)
			{
				if (tex[s])
					tex[s]->AddRef();
				b.tex[s] = tex[s];
			}
			for (uint32_t i = 0; i < kMaxXf; i++)
				b.xf[i] = xf[i];
			b.has_vp = true;
			b.vp = vp;
			b.has_mat = true;
			b.mat = material;
			for (auto& l : lights)
			{
				b.lights[l.first] = l.second.l;
				b.light_enable[l.first] = l.second.enabled;
			}
			return;
		}
		for (auto& p : b.rs)
			p.second = rs[p.first];
		for (auto& p : b.tss)
			p.second = tss[p.first >> 8][p.first & 0xff];
		for (auto& p : b.tex)
		{
			if (tex[p.first])
				tex[p.first]->AddRef();
			if (p.second)
				p.second->Release();
			p.second = tex[p.first];
		}
		for (auto& p : b.xf)
			p.second = xf[p.first];
		if (b.has_vp)
			b.vp = vp;
		if (b.has_mat)
			b.mat = material;
		for (auto& p : b.lights)
		{
			auto it = lights.find(p.first);
			if (it != lights.end())
				p.second = it->second.l;
		}
		for (auto& p : b.light_enable)
		{
			auto it = lights.find(p.first);
			if (it != lights.end())
				p.second = it->second.enabled;
		}
	}
	STDMETHOD(ApplyStateBlock)(DWORD h) override
	{
		auto it = blocks.find(h);
		if (it == blocks.end())
			return DDERR_INVALIDPARAMS;
		ApplyBlock(*it->second);
		return D3D_OK;
	}
	STDMETHOD(CaptureStateBlock)(DWORD h) override
	{
		auto it = blocks.find(h);
		if (it == blocks.end())
			return DDERR_INVALIDPARAMS;
		CaptureInto(*it->second, false);
		return D3D_OK;
	}
	STDMETHOD(DeleteStateBlock)(DWORD h) override
	{
		auto it = blocks.find(h);
		if (it == blocks.end())
			return DDERR_INVALIDPARAMS;
		delete it->second;
		blocks.erase(it);
		return D3D_OK;
	}
	STDMETHOD(CreateStateBlock)(D3DSTATEBLOCKTYPE, LPDWORD handle) override
	{
		// Every block type captures the full state (a superset of pixel / vertex state).
		StateBlock* b = new StateBlock();
		CaptureInto(*b, true);
		DWORD h = next_block++;
		blocks[h] = b;
		*handle = h;
		return D3D_OK;
	}

	STDMETHOD(PreLoad)(LPDIRECTDRAWSURFACE7) override { return D3D_OK; }

	// ---- textures
	void SetTextureImpl(uint32_t stage, Surface* t)
	{
		if (t)
			t->AddRef();
		if (tex[stage])
			tex[stage]->Release();
		tex[stage] = t;
	}
	STDMETHOD(GetTexture)(DWORD stage, LPDIRECTDRAWSURFACE7* out) override
	{
		if (stage >= kMaxStages)
			return DDERR_INVALIDPARAMS;
		if (tex[stage])
			tex[stage]->AddRef();
		*out = tex[stage];
		return D3D_OK;
	}
	STDMETHOD(SetTexture)(DWORD stage, LPDIRECTDRAWSURFACE7 s) override
	{
		gpu::Guard g;
		if (stage >= kMaxStages)
			return DDERR_INVALIDPARAMS;
		Surface* t = static_cast<Surface*>(s);
		if (stage >= 2 && t)
			NoteOnce("texture stage >= 2");
		if (recording)
		{
			if (t)
				t->AddRef();
			auto& slot = recording->tex[stage];
			if (slot)
				slot->Release();
			slot = t;
			return D3D_OK;
		}
		SetTextureImpl(stage, t);
		return D3D_OK;
	}
	STDMETHOD(GetTextureStageState)(DWORD stage, D3DTEXTURESTAGESTATETYPE type, LPDWORD v) override
	{
		if (stage >= kMaxStages || (uint32_t)type >= kMaxTss)
			return DDERR_INVALIDPARAMS;
		*v = tss[stage][(uint32_t)type];
		return D3D_OK;
	}
	STDMETHOD(SetTextureStageState)(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD v) override
	{
		uint32_t t = (uint32_t)type;
		if (stage >= kMaxStages || t >= kMaxTss)
			return DDERR_INVALIDPARAMS;
		if (stage < 2 && t == D3DTSS_TEXCOORDINDEX && (v >> 16) > 3)
			NoteOnce("texture coordinate generation");
		if (stage >= 2 && t == D3DTSS_COLOROP && v != D3DTOP_DISABLE)
			NoteOnce("color operation on a stage >= 2");
		if (recording)
		{
			if (t == D3DTSS_ADDRESS)
			{
				recording->tss[stage << 8 | 13] = v;
				recording->tss[stage << 8 | 14] = v;
			}
			recording->tss[stage << 8 | t] = v;
			return D3D_OK;
		}
		if (t == D3DTSS_ADDRESS)
			tss[stage][13] = tss[stage][14] = v;
		tss[stage][t] = v;
		return D3D_OK;
	}
	STDMETHOD(ValidateDevice)(LPDWORD passes) override
	{
		if (passes)
			*passes = 1;
		return D3D_OK;
	}

	// ---- uniforms / pipeline
	void BuildUniforms(FFUniforms* u, bool pretransformed, uint32_t fvf)
	{
		memset(u, 0, sizeof(*u));
		const Mat& world = xf[D3DTRANSFORMSTATE_WORLD];
		const Mat& view = xf[D3DTRANSFORMSTATE_VIEW];
		const Mat& proj = xf[D3DTRANSFORMSTATE_PROJECTION];
		memcpy(u->world, world.m, 64);
		memcpy(u->view, view.m, 64);
		memcpy(u->proj, proj.m, 64);
		Mat nm = NormalMatrix(MatMul(world, view));
		memcpy(u->normal_mat, nm.m, 64);
		u->rt[0] = (float)target->w;
		u->rt[1] = (float)target->h;
		u->rt[2] = (float)std::max<DWORD>(vp.dwWidth, 1);
		u->rt[3] = (float)std::max<DWORD>(vp.dwHeight, 1);
		uint32_t bits = 0;
		if (pretransformed)
			bits |= FF_PRETRANSFORMED;
		if (!pretransformed && rs[D3DRENDERSTATE_LIGHTING])
			bits |= FF_LIGHTING;
		if (fvf & 0x10)
			bits |= FF_HAS_NORMAL;
		if (fvf & 0x40)
			bits |= FF_HAS_DIFFUSE;
		if (fvf & 0x80)
			bits |= FF_HAS_SPECULAR;
		if (rs[D3DRENDERSTATE_SPECULARENABLE])
			bits |= FF_SPECULAR_ENABLE;
		if (rs[D3DRENDERSTATE_LOCALVIEWER])
			bits |= FF_LOCAL_VIEWER;
		if (rs[D3DRENDERSTATE_NORMALIZENORMALS])
			bits |= FF_NORMALIZE;
		if (rs[D3DRENDERSTATE_COLORKEYENABLE])
			bits |= FF_COLORKEY;
		if (rs[D3DRENDERSTATE_ALPHATESTENABLE])
			bits |= FF_ALPHATEST;
		if (rs[D3DRENDERSTATE_COLORVERTEX])
			bits |= FF_COLOR_VERTEX;
		if (rs[D3DRENDERSTATE_FOGENABLE])
			bits |= FF_FOG;
		uint32_t table = rs[D3DRENDERSTATE_FOGTABLEMODE];
		uint32_t vmode = rs[D3DRENDERSTATE_FOGVERTEXMODE];
		uint32_t fog_mode = table ? table : (vmode && !pretransformed ? vmode : 0);
		u->flags[0] = bits;
		u->flags[1] = rs[D3DRENDERSTATE_ALPHAFUNC];
		u->flags[2] = fog_mode;
		u->alpha_fog[0] = (float)(rs[D3DRENDERSTATE_ALPHAREF] & 0xff);
		u->alpha_fog[1] = BitsToFloat(rs[D3DRENDERSTATE_FOGSTART]);
		u->alpha_fog[2] = BitsToFloat(rs[D3DRENDERSTATE_FOGEND]);
		u->alpha_fog[3] = BitsToFloat(rs[D3DRENDERSTATE_FOGDENSITY]);
		ArgbF(rs[D3DRENDERSTATE_FOGCOLOR], u->fog_color);
		ArgbF(rs[D3DRENDERSTATE_AMBIENT], u->ambient);
		ArgbF(rs[D3DRENDERSTATE_TEXTUREFACTOR], u->tfactor);
		auto col = [](const D3DCOLORVALUE& c, float* o) {
			o[0] = c.r;
			o[1] = c.g;
			o[2] = c.b;
			o[3] = c.a;
		};
		col(material.dcvDiffuse, u->mat_diffuse);
		col(material.dcvAmbient, u->mat_ambient);
		col(material.dcvSpecular, u->mat_specular);
		col(material.dcvEmissive, u->mat_emissive);
		u->mat_power[0] = material.dvPower;
		auto src = [&](uint32_t v) -> uint32_t {
			v = std::min<uint32_t>(v, 2);
			if (v == 1 && !(fvf & 0x40))
				return 0;
			if (v == 2 && !(fvf & 0x80))
				return 0;
			return v;
		};
		u->color_src[0] = src(rs[D3DRENDERSTATE_DIFFUSEMATERIALSOURCE]);
		u->color_src[1] = src(rs[D3DRENDERSTATE_AMBIENTMATERIALSOURCE]);
		u->color_src[2] = src(rs[D3DRENDERSTATE_SPECULARMATERIALSOURCE]);
		u->color_src[3] = src(rs[D3DRENDERSTATE_EMISSIVEMATERIALSOURCE]);
		int li = 0;
		for (auto& e : lights)
		{
			if (li >= 8)
				break;
			if (!e.second.enabled)
				continue;
			const D3DLIGHT7& l = e.second.l;
			FFLight& o = u->lights[li++];
			float p[3] = {l.dvPosition.x, l.dvPosition.y, l.dvPosition.z};
			float d[3] = {l.dvDirection.x, l.dvDirection.y, l.dvDirection.z};
			float vp3[3], vd3[3];
			XformPoint(view, p, vp3);
			XformDir(view, d, vd3);
			o.kind[0] = (uint32_t)l.dltType;
			col(l.dcvDiffuse, o.diffuse);
			col(l.dcvSpecular, o.specular);
			col(l.dcvAmbient, o.ambient);
			o.position[0] = vp3[0];
			o.position[1] = vp3[1];
			o.position[2] = vp3[2];
			o.position[3] = 1.0f;
			o.direction[0] = vd3[0];
			o.direction[1] = vd3[1];
			o.direction[2] = vd3[2];
			o.params[0] = l.dvRange <= 0.0f ? 3.4e38f : l.dvRange;
			o.params[1] = l.dvFalloff;
			o.params[2] = l.dvAttenuation0;
			o.params[3] = l.dvAttenuation1;
			o.params2[0] = l.dvAttenuation2;
			o.params2[1] = std::cos(l.dvTheta / 2.0f);
			o.params2[2] = std::cos(l.dvPhi / 2.0f);
		}
		for (int s = 0; s < 2; s++)
		{
			const uint32_t* t = tss[s];
			FFStage& st = u->stages[s];
			st.ops[0] = t[1];
			st.ops[1] = t[2];
			st.ops[2] = t[3];
			st.ops[3] = t[4];
			st.ops2[0] = t[5];
			st.ops2[1] = t[6];
			st.ops2[2] = t[11];
			st.ops2[3] = tex[s] ? 1 : 0;
			st.tt[0] = t[24] & 0xff;
			st.tt[1] = (t[24] & 0x100) ? 1 : 0;
			memcpy(st.texmat, xf[16 + s].m, 64);
		}
		// A disabled stage 0 color op ends the cascade at the diffuse color.
		if (tss[0][1] == 1)
		{
			FFStage& s0 = u->stages[0];
			s0.ops[0] = 2;
			s0.ops[1] = 0;
			s0.ops[2] = 0;
			s0.ops[3] = 2;
			s0.ops2[0] = s0.ops2[1] = s0.ops2[2] = s0.ops2[3] = 0;
			s0.tt[0] = s0.tt[1] = 0;
			u->stages[1].ops[0] = 1;
		}
	}

	gpu::SamplerKey SamplerFor(int s)
	{
		const uint32_t* t = tss[s];
		auto filt = [](uint32_t v) -> uint8_t { return v >= 2 ? 2 : 1; };
		gpu::SamplerKey k;
		k.mag = filt(t[16]);
		k.min = filt(t[17]);
		k.mip = (uint8_t)std::clamp<uint32_t>(t[18], 1, 3);
		k.addr_u = (uint8_t)std::clamp<uint32_t>(t[13], 1, 4);
		k.addr_v = (uint8_t)std::clamp<uint32_t>(t[14], 1, 4);
		return k;
	}

	void NoteOnce(const char* what)
	{
		static std::map<std::string, bool> seen;
		if (!seen[what])
		{
			seen[what] = true;
			LogF("Direct3D: %s is not implemented", what);
		}
	}

	// ---- drawing
	HRESULT Draw(uint32_t prim, uint32_t fvf, const uint8_t* verts, uint32_t first, uint32_t nverts,
	             const uint16_t* indices, uint32_t nindices)
	{
		gpu::Guard g;
		if (!verts || !FvfStride(fvf))
			return D3DERR_INVALIDVERTEXFORMAT;
		if (!(fvf & 0xe))
			return D3DERR_INVALIDVERTEXFORMAT;
		gpu::Topology topo;
		uint32_t count = indices ? nindices : nverts;
		if (!PrimitiveIndices(prim, count, indices, &topo, idx_scratch))
			return D3DERR_INVALIDPRIMITIVETYPE;
		if (idx_scratch.empty())
			return D3D_OK;
		for (uint32_t i : idx_scratch)
			if (i >= nverts)
				return D3DERR_INVALIDVERTEXFORMAT;
		if (!target->PrepareTarget(false))
			return DDERR_GENERIC;
		ReadVertices(verts, fvf, first, nverts, vtx_scratch);

		bool pre = (fvf & 0xe) == 0x4;
		FFUniforms u;
		BuildUniforms(&u, pre, fvf);
		gpu::DrawDesc dd;
		dd.target = target->tex;
		SDL_GPUTexture* depth = target->zbuf ? target->zbuf->DepthTexture() : nullptr;
		dd.depth = depth;
		dd.pipe.topology = topo;
		dd.pipe.blend = rs[D3DRENDERSTATE_ALPHABLENDENABLE] != 0;
		dd.pipe.src = (uint8_t)rs[D3DRENDERSTATE_SRCBLEND];
		dd.pipe.dst = (uint8_t)rs[D3DRENDERSTATE_DESTBLEND];
		dd.pipe.has_depth = depth != nullptr;
		dd.pipe.depth_test = depth && rs[D3DRENDERSTATE_ZENABLE] != 0;
		dd.pipe.depth_func = (uint8_t)rs[D3DRENDERSTATE_ZFUNC];
		dd.pipe.depth_write = rs[D3DRENDERSTATE_ZWRITEENABLE] != 0;
		dd.pipe.cull = (uint8_t)rs[D3DRENDERSTATE_CULLMODE];
		dd.pipe.wire = rs[D3DRENDERSTATE_FILLMODE] == 2;
		dd.pipe.color_write = 1;
		dd.pipe.zbias = (int8_t)std::clamp<int32_t>((int32_t)rs[D3DRENDERSTATE_ZBIAS], -127, 127);
		dd.uniforms = &u;
		for (int s = 0; s < 2; s++)
		{
			if (tex[s] && tex[s]->SyncToGPU(false))
				dd.tex[s] = tex[s]->tex;
			dd.sampler[s] = SamplerFor(s);
		}
		// A texture stage whose texture failed to load behaves as "no texture".
		if (pre)
			dd.viewport = {0, 0, (float)target->w, (float)target->h, 0, 1};
		else
			dd.viewport = {(float)vp.dwX, (float)vp.dwY, (float)vp.dwWidth, (float)vp.dwHeight, vp.dvMinZ, vp.dvMaxZ};
		dd.scissor[0] = (int)vp.dwX;
		dd.scissor[1] = (int)vp.dwY;
		dd.scissor[2] = (int)vp.dwWidth;
		dd.scissor[3] = (int)vp.dwHeight;
		gpu::CmdDraw(dd, vtx_scratch.data(), (uint32_t)vtx_scratch.size(), idx_scratch.data(),
		             (uint32_t)idx_scratch.size());
		target->MarkGPUWritten();
		return D3D_OK;
	}

	STDMETHOD(DrawPrimitive)(D3DPRIMITIVETYPE prim, DWORD fvf, LPVOID verts, DWORD n, DWORD) override
	{
		return Draw(prim, fvf, (const uint8_t*)verts, 0, n, nullptr, 0);
	}
	STDMETHOD(DrawIndexedPrimitive)(D3DPRIMITIVETYPE prim, DWORD fvf, LPVOID verts, DWORD n, LPWORD idx, DWORD ni,
	                                DWORD) override
	{
		return Draw(prim, fvf, (const uint8_t*)verts, 0, n, idx, ni);
	}
	STDMETHOD(DrawPrimitiveVB)(D3DPRIMITIVETYPE prim, LPDIRECT3DVERTEXBUFFER7 vb, DWORD start, DWORD n, DWORD) override
	{
		VertexBuffer* v = static_cast<VertexBuffer*>(vb);
		if (!v)
			return DDERR_INVALIDPARAMS;
		return Draw(prim, v->desc.dwFVF, v->data.data(), start, n, nullptr, 0);
	}
	STDMETHOD(DrawIndexedPrimitiveVB)(D3DPRIMITIVETYPE prim, LPDIRECT3DVERTEXBUFFER7 vb, DWORD start, DWORD n,
	                                  LPWORD idx, DWORD ni, DWORD) override
	{
		VertexBuffer* v = static_cast<VertexBuffer*>(vb);
		if (!v)
			return DDERR_INVALIDPARAMS;
		// Indices are relative to `start`; ReadVertices() is handed the window [start, start + n).
		return Draw(prim, v->desc.dwFVF, v->data.data(), start, n, idx, ni);
	}
	STDMETHOD(DrawPrimitiveStrided)(D3DPRIMITIVETYPE, DWORD, LPD3DDRAWPRIMITIVESTRIDEDDATA, DWORD, DWORD) override
	{
		BW1_UNIMPLEMENTED("IDirect3DDevice7::DrawPrimitiveStrided");
	}
	STDMETHOD(DrawIndexedPrimitiveStrided)(D3DPRIMITIVETYPE, DWORD, LPD3DDRAWPRIMITIVESTRIDEDDATA, DWORD, LPWORD, DWORD,
	                                       DWORD) override
	{
		BW1_UNIMPLEMENTED("IDirect3DDevice7::DrawIndexedPrimitiveStrided");
	}
	STDMETHOD(SetClipStatus)(LPD3DCLIPSTATUS) override { BW1_UNIMPLEMENTED("IDirect3DDevice7::SetClipStatus"); }
	STDMETHOD(GetClipStatus)(LPD3DCLIPSTATUS) override { BW1_UNIMPLEMENTED("IDirect3DDevice7::GetClipStatus"); }
	STDMETHOD(ComputeSphereVisibility)(LPD3DVECTOR, LPD3DVALUE, DWORD, DWORD, LPDWORD) override
	{
		BW1_UNIMPLEMENTED("IDirect3DDevice7::ComputeSphereVisibility");
	}
	STDMETHOD(Load)(LPDIRECTDRAWSURFACE7 dest, LPPOINT dp, LPDIRECTDRAWSURFACE7 src, LPRECT sr, DWORD) override
	{
		Surface* s = static_cast<Surface*>(src);
		if (!dest || !s)
			return DDERR_INVALIDPARAMS;
		RECT srect = sr ? *sr : RECT{0, 0, s->w, s->h};
		RECT drect = {dp ? dp->x : 0, dp ? dp->y : 0, (dp ? dp->x : 0) + (srect.right - srect.left),
		              (dp ? dp->y : 0) + (srect.bottom - srect.top)};
		return dest->Blt(&drect, src, &srect, 0, nullptr);
	}
	STDMETHOD(SetClipPlane)(DWORD, D3DVALUE*) override { BW1_UNIMPLEMENTED("IDirect3DDevice7::SetClipPlane"); }
	STDMETHOD(GetClipPlane)(DWORD, D3DVALUE*) override { BW1_UNIMPLEMENTED("IDirect3DDevice7::GetClipPlane"); }
	STDMETHOD(GetInfo)(DWORD, LPVOID, DWORD) override { return S_FALSE; }
};

HRESULT Direct3D::CreateDevice(REFCLSID kind, LPDIRECTDRAWSURFACE7 s, LPDIRECT3DDEVICE7* out)
{
	gpu::Guard g;
	if (!s || !out)
		return DDERR_INVALIDPARAMS;
	if (!IsIID(kind, IID_IDirect3DHALDevice) && !IsIID(kind, IID_IDirect3DTnLHalDevice) &&
	    !IsIID(kind, IID_IDirect3DRGBDevice) && !IsIID(kind, IID_IDirect3DMMXDevice))
		return D3DERR_INVALID_DEVICE;
	Surface* target = static_cast<Surface*>(s);
	if (target->is_z || target->fmt.IsDXT())
		return DDERR_INVALIDPARAMS;
	target->force_rt = true;
	Device* d = new Device(this, target, kind);
	dd->device = d;
	*out = d;
	return D3D_OK;
}

// --- window mapping -----------------------------------------------------------------------------------

bool WindowToScreen(float wx, float wy, int* sx, int* sy)
{
	gpu::PresentInfo p = gpu::LastPresent();
	if (p.w <= 0 || p.h <= 0 || p.src_w <= 0 || p.src_h <= 0)
		return false;
	float fx = (wx - p.x) * p.src_w / p.w;
	float fy = (wy - p.y) * p.src_h / p.h;
	*sx = (int)std::floor(fx);
	*sy = (int)std::floor(fy);
	return true;
}

} // namespace bw1::dd
