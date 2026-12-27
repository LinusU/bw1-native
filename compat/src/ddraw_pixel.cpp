#include "ddraw_pixel.h"

#include <algorithm>
#include <cstring>

namespace bw1::dd
{

PixFmt PixFmt::Rgb565()
{
	PixFmt f;
	f.flags = DDPF_RGB;
	f.bpp = 16;
	f.r = 0xf800;
	f.g = 0x07e0;
	f.b = 0x001f;
	return f;
}
PixFmt PixFmt::Xrgb1555()
{
	PixFmt f;
	f.flags = DDPF_RGB;
	f.bpp = 16;
	f.r = 0x7c00;
	f.g = 0x03e0;
	f.b = 0x001f;
	return f;
}
PixFmt PixFmt::Argb1555()
{
	PixFmt f = Xrgb1555();
	f.flags |= DDPF_ALPHAPIXELS;
	f.a = 0x8000;
	return f;
}
PixFmt PixFmt::Argb4444()
{
	PixFmt f;
	f.flags = DDPF_RGB | DDPF_ALPHAPIXELS;
	f.bpp = 16;
	f.r = 0x0f00;
	f.g = 0x00f0;
	f.b = 0x000f;
	f.a = 0xf000;
	return f;
}
PixFmt PixFmt::Xrgb8888()
{
	PixFmt f;
	f.flags = DDPF_RGB;
	f.bpp = 32;
	f.r = 0x00ff0000;
	f.g = 0x0000ff00;
	f.b = 0x000000ff;
	return f;
}
PixFmt PixFmt::Argb8888()
{
	PixFmt f = Xrgb8888();
	f.flags |= DDPF_ALPHAPIXELS;
	f.a = 0xff000000;
	return f;
}
PixFmt PixFmt::Dxt(uint32_t fourcc)
{
	PixFmt f;
	f.flags = DDPF_FOURCC;
	f.fourcc = fourcc;
	f.bpp = fourcc == kDXT1 ? 4 : 8;
	return f;
}
PixFmt PixFmt::Depth(uint32_t bits)
{
	PixFmt f;
	f.flags = DDPF_ZBUFFER;
	f.zbits = bits;
	f.bpp = bits <= 16 ? 16 : 32;
	return f;
}
PixFmt PixFmt::Pal8()
{
	PixFmt f;
	f.flags = DDPF_PALETTEINDEXED8 | DDPF_RGB;
	f.bpp = 8;
	return f;
}

PixFmt FromDDPF(const DDPIXELFORMAT& pf)
{
	PixFmt f;
	f.flags = pf.dwFlags;
	f.bpp = pf.dwRGBBitCount;
	f.r = pf.dwRBitMask;
	f.g = pf.dwGBitMask;
	f.b = pf.dwBBitMask;
	f.a = pf.dwRGBAlphaBitMask;
	f.fourcc = pf.dwFourCC;
	if (pf.dwFlags & DDPF_ZBUFFER)
	{
		f.zbits = pf.dwZBufferBitDepth;
		f.bpp = pf.dwZBufferBitDepth <= 16 ? 16 : 32;
		f.r = f.g = f.b = f.a = 0;
	}
	if (f.IsFourCC())
	{
		f.bpp = f.fourcc == PixFmt::kDXT1 ? 4 : 8;
		f.r = f.g = f.b = f.a = 0;
	}
	return f;
}

void ToDDPF(const PixFmt& f, DDPIXELFORMAT* pf)
{
	memset(pf, 0, sizeof(*pf));
	pf->dwSize = sizeof(DDPIXELFORMAT);
	pf->dwFlags = f.flags;
	if (f.IsFourCC())
	{
		pf->dwFourCC = f.fourcc;
		return;
	}
	if (f.IsZ())
	{
		pf->dwZBufferBitDepth = f.bpp;
		pf->dwStencilBitDepth = 0;
		pf->dwZBitMask = f.zbits <= 16 ? 0xffffu : (f.zbits >= 32 ? 0xffffffffu : (1u << f.zbits) - 1);
		return;
	}
	pf->dwRGBBitCount = f.bpp;
	pf->dwRBitMask = f.r;
	pf->dwGBitMask = f.g;
	pf->dwBBitMask = f.b;
	pf->dwRGBAlphaBitMask = f.a;
}

uint32_t RowBytes(const PixFmt& f, int w)
{
	if (f.IsDXT())
		return (uint32_t)((std::max(w, 1) + 3) / 4) * (f.fourcc == PixFmt::kDXT1 ? 8 : 16);
	return (uint32_t)(((uint64_t)w * f.bpp + 7) / 8);
}

size_t ImageBytes(const PixFmt& f, int w, int h)
{
	if (f.IsDXT())
		return (size_t)RowBytes(f, w) * ((std::max(h, 1) + 3) / 4);
	return (size_t)RowBytes(f, w) * h;
}

namespace
{

struct Chan
{
	uint32_t mask = 0;
	int shift = 0;
	int bits = 0;
	uint8_t to8[256] = {}; // for bits <= 8
	void Init(uint32_t m)
	{
		mask = m;
		if (!m)
			return;
		shift = __builtin_ctz(m);
		bits = __builtin_popcount(m);
		if (bits <= 8)
		{
			// The number's own high bits fill the missing low ones.
			for (uint32_t v = 0; v < 1u << bits; v++)
			{
				uint32_t wide = 0;
				for (int at = 8 - bits; at > -bits; at -= bits)
					wide |= at >= 0 ? v << at : v >> -at;
				to8[v] = (uint8_t)wide;
			}
		}
	}
	uint8_t Get(uint32_t raw) const
	{
		uint32_t v = (raw & mask) >> shift;
		if (bits <= 8)
			return to8[v];
		return (uint8_t)(v >> (bits - 8));
	}
	uint32_t Put(uint8_t c) const
	{
		if (!mask)
			return 0;
		uint32_t v = bits <= 8 ? (uint32_t)c >> (8 - bits) : (uint32_t)c << (bits - 8);
		return (v << shift) & mask;
	}
};

struct Codec
{
	Chan r, g, b, a;
	explicit Codec(const PixFmt& f)
	{
		r.Init(f.r);
		g.Init(f.g);
		b.Init(f.b);
		a.Init(f.a);
	}
};

inline uint32_t Load(const uint8_t* p, uint32_t bytes)
{
	switch (bytes)
	{
	case 1: return p[0];
	case 2: return p[0] | p[1] << 8;
	case 3: return p[0] | p[1] << 8 | p[2] << 16;
	default: return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
	}
}
inline void Store(uint8_t* p, uint32_t bytes, uint32_t v)
{
	for (uint32_t i = 0; i < bytes; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

// --- S3TC ---------------------------------------------------------------------------------------

void Rgb565To888(uint16_t c, uint8_t out[3])
{
	uint32_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
	out[0] = (uint8_t)((r << 3) | (r >> 2));
	out[1] = (uint8_t)((g << 2) | (g >> 4));
	out[2] = (uint8_t)((b << 3) | (b >> 2));
}

void ColorPalette(uint16_t c0, uint16_t c1, bool dxt1, uint8_t pal[4][4])
{
	uint8_t p0[3], p1[3];
	Rgb565To888(c0, p0);
	Rgb565To888(c1, p1);
	for (int k = 0; k < 3; k++)
	{
		pal[0][k] = p0[k];
		pal[1][k] = p1[k];
	}
	pal[0][3] = pal[1][3] = 255;
	if (c0 > c1 || !dxt1)
	{
		for (int k = 0; k < 3; k++)
		{
			pal[2][k] = (uint8_t)((2 * p0[k] + p1[k]) / 3);
			pal[3][k] = (uint8_t)((p0[k] + 2 * p1[k]) / 3);
		}
		pal[2][3] = pal[3][3] = 255;
	}
	else
	{
		for (int k = 0; k < 3; k++)
			pal[2][k] = (uint8_t)((p0[k] + p1[k]) / 2);
		pal[2][3] = 255;
		pal[3][0] = pal[3][1] = pal[3][2] = pal[3][3] = 0;
	}
}

void ColorBlock(const uint8_t* b, uint8_t out[16][4], bool dxt1)
{
	uint16_t c0 = b[0] | b[1] << 8, c1 = b[2] | b[3] << 8;
	uint8_t pal[4][4];
	ColorPalette(c0, c1, dxt1, pal);
	uint32_t bits = b[4] | b[5] << 8 | b[6] << 16 | (uint32_t)b[7] << 24;
	for (int i = 0; i < 16; i++)
		memcpy(out[i], pal[(bits >> (2 * i)) & 3], 4);
}

void AlphaPalette(uint8_t a0, uint8_t a1, uint8_t out[8])
{
	out[0] = a0;
	out[1] = a1;
	int n = a0 > a1 ? 7 : 5;
	for (int k = 1; k < n; k++)
		out[k + 1] = (uint8_t)(((n - k) * a0 + k * a1) / n);
	if (n == 5)
	{
		out[6] = 0;
		out[7] = 255;
	}
}

void DecodeDXT(uint32_t fourcc, int w, int h, const uint8_t* data, uint8_t* rgba)
{
	int bw = (w + 3) / 4, bh = (h + 3) / 4;
	int bsize = fourcc == PixFmt::kDXT1 ? 8 : 16;
	for (int by = 0; by < bh; by++)
	{
		for (int bx = 0; bx < bw; bx++)
		{
			const uint8_t* blk = data + (size_t)(by * bw + bx) * bsize;
			uint8_t px[16][4];
			if (fourcc == PixFmt::kDXT1)
			{
				ColorBlock(blk, px, true);
			}
			else if (fourcc == PixFmt::kDXT3)
			{
				ColorBlock(blk + 8, px, false);
				for (int i = 0; i < 16; i++)
					px[i][3] = (uint8_t)(((blk[i / 2] >> ((i % 2) * 4)) & 15) * 17);
			}
			else
			{
				ColorBlock(blk + 8, px, false);
				uint8_t ap[8];
				AlphaPalette(blk[0], blk[1], ap);
				uint64_t bits = 0;
				for (int i = 0; i < 6; i++)
					bits |= (uint64_t)blk[2 + i] << (8 * i);
				for (int i = 0; i < 16; i++)
					px[i][3] = ap[(bits >> (3 * i)) & 7];
			}
			for (int i = 0; i < 16; i++)
			{
				int x = bx * 4 + (i % 4), y = by * 4 + (i / 4);
				if (x < w && y < h)
					memcpy(rgba + ((size_t)y * w + x) * 4, px[i], 4);
			}
		}
	}
}

uint16_t Pack565(const uint8_t* p) { return (uint16_t)(((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3)); }

int RgbDist(const uint8_t* a, const uint8_t* b)
{
	int d = 0;
	for (int k = 0; k < 3; k++)
		d += (a[k] - b[k]) * (a[k] - b[k]);
	return d;
}

void EncodeBlock(uint32_t fourcc, const uint8_t px[16][4], uint8_t* out)
{
	bool dxt1 = fourcc == PixFmt::kDXT1;
	bool transparent = false;
	if (dxt1)
		for (int i = 0; i < 16; i++)
			transparent |= px[i][3] < 128;
	int opaque[16], n = 0;
	for (int i = 0; i < 16; i++)
		if (!transparent || px[i][3] >= 128)
			opaque[n++] = i;
	uint16_t c0 = 0, c1 = 0;
	if (n)
	{
		c0 = c1 = Pack565(px[opaque[0]]);
		int widest = 0;
		for (int i = 0; i < n; i++)
			for (int j = i + 1; j < n; j++)
			{
				int d = RgbDist(px[opaque[i]], px[opaque[j]]);
				if (d > widest)
				{
					widest = d;
					c0 = Pack565(px[opaque[i]]);
					c1 = Pack565(px[opaque[j]]);
				}
			}
	}
	if ((transparent && c0 > c1) || (!transparent && c0 < c1))
		std::swap(c0, c1);
	if (dxt1 && !transparent && c0 == c1)
	{
		if (c0 == 0)
			c0 = 1;
		else
			c1--;
	}
	uint8_t pal[4][4];
	ColorPalette(c0, c1, dxt1, pal);
	uint32_t sel = 0;
	for (int i = 0; i < 16; i++)
	{
		int index;
		if (transparent && px[i][3] < 128)
		{
			index = 3;
		}
		else
		{
			int best = 1 << 30;
			index = 0;
			int count = transparent ? 3 : 4;
			for (int k = 0; k < count; k++)
			{
				int d = RgbDist(px[i], pal[k]);
				if (d < best)
				{
					best = d;
					index = k;
				}
			}
		}
		sel |= (uint32_t)index << (i * 2);
	}
	uint8_t* color = out;
	if (!dxt1)
	{
		color = out + 8;
		if (fourcc == PixFmt::kDXT3)
		{
			uint64_t alpha = 0;
			for (int i = 0; i < 16; i++)
				alpha |= (uint64_t)(px[i][3] >> 4) << (i * 4);
			for (int i = 0; i < 8; i++)
				out[i] = (uint8_t)(alpha >> (8 * i));
		}
		else
		{
			uint8_t a0 = 0, a1 = 255;
			for (int i = 0; i < 16; i++)
			{
				a0 = std::max(a0, px[i][3]);
				a1 = std::min(a1, px[i][3]);
			}
			uint8_t ap[8];
			AlphaPalette(a0, a1, ap);
			uint64_t alpha = 0;
			for (int i = 0; i < 16; i++)
			{
				int best = 1 << 30, index = 0;
				for (int k = 0; k < 8; k++)
				{
					int d = std::abs((int)ap[k] - (int)px[i][3]);
					if (d < best)
					{
						best = d;
						index = k;
					}
				}
				alpha |= (uint64_t)index << (i * 3);
			}
			out[0] = a0;
			out[1] = a1;
			for (int i = 0; i < 6; i++)
				out[2 + i] = (uint8_t)(alpha >> (8 * i));
		}
	}
	color[0] = (uint8_t)c0;
	color[1] = (uint8_t)(c0 >> 8);
	color[2] = (uint8_t)c1;
	color[3] = (uint8_t)(c1 >> 8);
	for (int i = 0; i < 4; i++)
		color[4 + i] = (uint8_t)(sel >> (8 * i));
}

void EncodeDXT(uint32_t fourcc, int w, int h, const uint8_t* rgba, uint8_t* data)
{
	int bw = (w + 3) / 4, bh = (h + 3) / 4;
	int bsize = fourcc == PixFmt::kDXT1 ? 8 : 16;
	for (int by = 0; by < bh; by++)
		for (int bx = 0; bx < bw; bx++)
		{
			uint8_t px[16][4];
			for (int i = 0; i < 16; i++)
			{
				int x = std::min(bx * 4 + (i % 4), w - 1), y = std::min(by * 4 + (i / 4), h - 1);
				memcpy(px[i], rgba + ((size_t)y * w + x) * 4, 4);
			}
			EncodeBlock(fourcc, px, data + (size_t)(by * bw + bx) * bsize);
		}
}

} // namespace

void DecodeRect(const PixFmt& f, const uint8_t* base, int pitch, int surf_w, int surf_h, int x, int y, int w, int h,
                uint8_t* rgba, const uint32_t* palette)
{
	if (f.IsDXT())
	{
		if (x == 0 && y == 0 && w == surf_w && h == surf_h)
		{
			DecodeDXT(f.fourcc, w, h, base, rgba);
		}
		else
		{
			// Rare: decode the whole surface and copy the rectangle out.
			std::vector<uint8_t> full((size_t)surf_w * surf_h * 4);
			DecodeDXT(f.fourcc, surf_w, surf_h, base, full.data());
			for (int j = 0; j < h; j++)
				memcpy(rgba + (size_t)j * w * 4, full.data() + ((size_t)(y + j) * surf_w + x) * 4, (size_t)w * 4);
		}
		return;
	}
	if (f.IsZ() || f.bpp == 0)
	{
		memset(rgba, 0, (size_t)w * h * 4);
		return;
	}
	uint32_t bytes = (f.bpp + 7) / 8;
	Codec c(f);
	bool has_alpha = f.a != 0;
	for (int j = 0; j < h; j++)
	{
		const uint8_t* row = base + (size_t)(y + j) * pitch + (size_t)x * bytes;
		uint8_t* out = rgba + (size_t)j * w * 4;
		if (f.IsIndexed())
		{
			for (int i = 0; i < w; i++)
			{
				uint32_t argb = palette ? palette[row[i]] : (0x010101u * row[i]);
				out[i * 4 + 0] = (uint8_t)(argb >> 16);
				out[i * 4 + 1] = (uint8_t)(argb >> 8);
				out[i * 4 + 2] = (uint8_t)argb;
				out[i * 4 + 3] = 255;
			}
			continue;
		}
		if (f.bpp == 16 && f.r == 0xf800 && f.g == 0x07e0 && f.b == 0x001f)
		{
			for (int i = 0; i < w; i++)
			{
				uint32_t v = row[i * 2] | row[i * 2 + 1] << 8;
				uint32_t r = v >> 11, g = (v >> 5) & 63, b = v & 31;
				out[i * 4 + 0] = (uint8_t)((r << 3) | (r >> 2));
				out[i * 4 + 1] = (uint8_t)((g << 2) | (g >> 4));
				out[i * 4 + 2] = (uint8_t)((b << 3) | (b >> 2));
				out[i * 4 + 3] = 255;
			}
			continue;
		}
		for (int i = 0; i < w; i++)
		{
			uint32_t v = Load(row + (size_t)i * bytes, bytes);
			out[i * 4 + 0] = c.r.mask ? c.r.Get(v) : 0;
			out[i * 4 + 1] = c.g.mask ? c.g.Get(v) : 0;
			out[i * 4 + 2] = c.b.mask ? c.b.Get(v) : 0;
			out[i * 4 + 3] = has_alpha ? c.a.Get(v) : 255;
		}
	}
}

void EncodeRect(const PixFmt& f, uint8_t* base, int pitch, int surf_w, int surf_h, int x, int y, int w, int h,
                const uint8_t* rgba, const uint32_t* palette)
{
	if (f.IsDXT())
	{
		if (x == 0 && y == 0 && w == surf_w && h == surf_h)
			EncodeDXT(f.fourcc, w, h, rgba, base);
		return;
	}
	if (f.IsZ() || f.bpp == 0)
		return;
	uint32_t bytes = (f.bpp + 7) / 8;
	Codec c(f);
	for (int j = 0; j < h; j++)
	{
		uint8_t* row = base + (size_t)(y + j) * pitch + (size_t)x * bytes;
		const uint8_t* in = rgba + (size_t)j * w * 4;
		if (f.IsIndexed())
		{
			for (int i = 0; i < w; i++)
				row[i] = (uint8_t)EncodeColor(f, in + i * 4, palette);
			continue;
		}
		for (int i = 0; i < w; i++)
		{
			uint32_t v = c.r.Put(in[i * 4 + 0]) | c.g.Put(in[i * 4 + 1]) | c.b.Put(in[i * 4 + 2]) |
			             c.a.Put(in[i * 4 + 3]);
			Store(row + (size_t)i * bytes, bytes, v);
		}
	}
}

uint32_t EncodeColor(const PixFmt& f, const uint8_t rgba[4], const uint32_t* palette)
{
	if (f.IsIndexed())
	{
		int best = 0, bd = 1 << 30;
		for (int i = 0; i < 256; i++)
		{
			uint32_t p = palette ? palette[i] : 0x010101u * i;
			int dr = (int)((p >> 16) & 255) - rgba[0], dg = (int)((p >> 8) & 255) - rgba[1],
			    db = (int)(p & 255) - rgba[2];
			int d = dr * dr + dg * dg + db * db;
			if (d < bd)
			{
				bd = d;
				best = i;
			}
		}
		return (uint32_t)best;
	}
	Codec c(f);
	return c.r.Put(rgba[0]) | c.g.Put(rgba[1]) | c.b.Put(rgba[2]) | c.a.Put(rgba[3]);
}

void DecodeColor(const PixFmt& f, uint32_t raw, uint8_t rgba[4], const uint32_t* palette)
{
	if (f.IsIndexed())
	{
		uint32_t argb = palette ? palette[raw & 255] : 0x010101u * (raw & 255);
		rgba[0] = (uint8_t)(argb >> 16);
		rgba[1] = (uint8_t)(argb >> 8);
		rgba[2] = (uint8_t)argb;
		rgba[3] = 255;
		return;
	}
	Codec c(f);
	rgba[0] = c.r.mask ? c.r.Get(raw) : 0;
	rgba[1] = c.g.mask ? c.g.Get(raw) : 0;
	rgba[2] = c.b.mask ? c.b.Get(raw) : 0;
	rgba[3] = f.a ? c.a.Get(raw) : 255;
}

uint32_t ReadRaw(const PixFmt& f, const uint8_t* base, int pitch, int x, int y)
{
	uint32_t bytes = (f.bpp + 7) / 8;
	return Load(base + (size_t)y * pitch + (size_t)x * bytes, bytes);
}

} // namespace bw1::dd
