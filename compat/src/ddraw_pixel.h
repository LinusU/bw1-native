// Pixel formats of DirectDraw surfaces and conversion to/from RGBA8 (R,G,B,A byte order).
#pragma once

#include <windows.h>
#include <ddraw.h>

#include <cstddef>
#include <cstdint>

namespace bw1::dd
{

struct PixFmt
{
	uint32_t flags = 0; // DDPF_*
	uint32_t bpp = 0;
	uint32_t r = 0, g = 0, b = 0, a = 0;
	uint32_t fourcc = 0;
	uint32_t zbits = 0;

	bool IsFourCC() const { return (flags & DDPF_FOURCC) != 0; }
	bool IsDXT() const { return IsFourCC() && (fourcc == kDXT1 || fourcc == kDXT3 || fourcc == kDXT5); }
	bool IsIndexed() const { return (flags & (DDPF_PALETTEINDEXED8 | DDPF_PALETTEINDEXED4)) != 0; }
	bool IsZ() const { return (flags & DDPF_ZBUFFER) != 0; }
	bool HasAlpha() const { return a != 0 || IsDXT() && fourcc != kDXT1; }
	bool operator==(const PixFmt& o) const
	{
		return flags == o.flags && bpp == o.bpp && r == o.r && g == o.g && b == o.b && a == o.a && fourcc == o.fourcc &&
		       zbits == o.zbits;
	}

	static constexpr uint32_t kDXT1 = 0x31545844; // 'DXT1'
	static constexpr uint32_t kDXT3 = 0x33545844; // 'DXT3'
	static constexpr uint32_t kDXT5 = 0x35545844; // 'DXT5'

	static PixFmt Rgb565();
	static PixFmt Xrgb1555();
	static PixFmt Argb1555();
	static PixFmt Argb4444();
	static PixFmt Xrgb8888();
	static PixFmt Argb8888();
	static PixFmt Dxt(uint32_t fourcc);
	static PixFmt Depth(uint32_t bits);
	static PixFmt Pal8();
};

PixFmt FromDDPF(const DDPIXELFORMAT& pf);
void ToDDPF(const PixFmt& f, DDPIXELFORMAT* pf);

// Bytes in one row (uncompressed) or in the whole image (DXT, returned by ImageBytes).
uint32_t RowBytes(const PixFmt& f, int w);
size_t ImageBytes(const PixFmt& f, int w, int h);

// 256 entries, 0xAARRGGBB (A ignored).
using PaletteTable = uint32_t[256];

// Decodes a w*h rectangle starting at pixel (x, y) into tight RGBA8. For DXT formats `base` is the whole
// image (the rectangle must then be the whole surface).
void DecodeRect(const PixFmt& f, const uint8_t* base, int pitch, int surf_w, int surf_h, int x, int y, int w, int h,
                uint8_t* rgba, const uint32_t* palette);
// Encodes tight RGBA8 into a rectangle. DXT: the rectangle must be the whole surface.
void EncodeRect(const PixFmt& f, uint8_t* base, int pitch, int surf_w, int surf_h, int x, int y, int w, int h,
                const uint8_t* rgba, const uint32_t* palette);

// Raw pixel value for a color (used by color fills).
uint32_t EncodeColor(const PixFmt& f, const uint8_t rgba[4], const uint32_t* palette);
void DecodeColor(const PixFmt& f, uint32_t raw, uint8_t rgba[4], const uint32_t* palette);

// Raw value at pixel (x, y), for color key comparison.
uint32_t ReadRaw(const PixFmt& f, const uint8_t* base, int pitch, int x, int y);

} // namespace bw1::dd
