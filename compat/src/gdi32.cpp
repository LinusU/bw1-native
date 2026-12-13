// GDI: the game uses it for two things. LoadImageA + CreateCompatibleDC + SelectObject + GetObjectA read
// .bmp files as DIB sections (LHConvert), and LHText::DrawSimple draws debug text into a DirectDraw
// surface's DC (CreateFontIndirectA, SelectObject, SetTextColor/SetBkColor/SetBkMode, TextOutA).
// Bitmaps are real; drawing text is not implemented (TextOutA fails loudly).
#include "user32_internal.h"

#include <cstdio>
#include <set>

namespace bw1::user32
{
namespace
{
struct GdiObject
{
	enum Kind
	{
		Bitmap,
		Font
	} kind;
	BITMAP bitmap = {};
	std::vector<uint8_t> bits;
	LOGFONTA font = {};
};

struct DcState
{
	HGDIOBJ bitmap = nullptr;
	HGDIOBJ font = nullptr;
	COLORREF textColor = 0;
	COLORREF backgroundColor = 0xFFFFFF;
	int backgroundMode = OPAQUE;
};

Immortal<std::mutex> g_lockStorage; // immortal, see immortal.h
std::mutex& g_lock = g_lockStorage.get();
std::set<GdiObject*> g_objects;
// Device contexts made by CreateCompatibleDC, plus the foreign ones (DirectDraw's) SelectObject and the
// Set* calls meet; all just remember what was selected.
std::map<HDC, DcState> g_dcs;
std::set<HDC> g_ownDcs;
GdiObject* g_defaultBitmap = nullptr;

GdiObject* NewObject(GdiObject::Kind kind)
{
	auto* object = new GdiObject();
	object->kind = kind;
	g_objects.insert(object);
	return object;
}

HGDIOBJ Handle(GdiObject* object) { return reinterpret_cast<HGDIOBJ>(object); }

GdiObject* Lookup(HGDIOBJ handle)
{
	auto* object = reinterpret_cast<GdiObject*>(handle);
	return g_objects.count(object) ? object : nullptr;
}

#pragma pack(push, 1)
struct BitmapFileHeader
{
	uint16_t type;
	uint32_t size;
	uint16_t reserved1, reserved2;
	uint32_t offBits;
};
struct BitmapInfoHeader
{
	uint32_t size;
	int32_t width, height;
	uint16_t planes, bitCount;
	uint32_t compression, sizeImage;
	int32_t xPelsPerMeter, yPelsPerMeter;
	uint32_t clrUsed, clrImportant;
};
#pragma pack(pop)
} // namespace

// Reads a .bmp file as LoadImage(LR_LOADFROMFILE | LR_CREATEDIBSECTION) would: bmBits points at the pixel
// rows in file order (bottom row first for a normal bitmap), each padded to 32 bits.
HBITMAP LoadBitmapFile(const char* path)
{
	std::string hostPath = bw1::TranslatePath(path);
	FILE* file = fopen(hostPath.c_str(), "rb");
	if (!file)
		return nullptr;
	BitmapFileHeader fileHeader;
	BitmapInfoHeader info;
	if (fread(&fileHeader, sizeof(fileHeader), 1, file) != 1 || fileHeader.type != 0x4D42 ||
	    fread(&info, sizeof(info), 1, file) != 1 || info.size < sizeof(BitmapInfoHeader))
	{
		fclose(file);
		return nullptr;
	}
	if (info.compression != 0 && info.compression != 3 /* BI_BITFIELDS */)
		BW1_UNIMPLEMENTED("LoadImageA of a compressed bitmap");
	int width = info.width;
	int height = info.height < 0 ? -info.height : info.height;
	size_t stride = (((size_t)width * info.bitCount + 31) / 32) * 4;
	std::vector<uint8_t> bits(stride * height);
	fseek(file, (long)fileHeader.offBits, SEEK_SET);
	bool ok = fread(bits.data(), 1, bits.size(), file) == bits.size();
	fclose(file);
	if (!ok)
		return nullptr;
	if (info.height < 0) // a top-down file: present it bottom-up like every other DIB section here
	{
		std::vector<uint8_t> flipped(bits.size());
		for (int row = 0; row < height; ++row)
			memcpy(&flipped[(size_t)(height - 1 - row) * stride], &bits[(size_t)row * stride], stride);
		bits.swap(flipped);
	}

	std::lock_guard<std::mutex> guard(g_lock);
	GdiObject* object = NewObject(GdiObject::Bitmap);
	object->bits = std::move(bits);
	object->bitmap.bmWidth = width;
	object->bitmap.bmHeight = height;
	object->bitmap.bmWidthBytes = (LONG)stride;
	object->bitmap.bmPlanes = 1;
	object->bitmap.bmBitsPixel = info.bitCount;
	object->bitmap.bmBits = object->bits.data();
	return reinterpret_cast<HBITMAP>(object);
}
} // namespace bw1::user32

using namespace bw1::user32;

extern "C"
{
HDC WINAPI CreateCompatibleDC(HDC hdc)
{
	(void)hdc;
	std::lock_guard<std::mutex> guard(g_lock);
	if (!g_defaultBitmap)
	{
		g_defaultBitmap = NewObject(GdiObject::Bitmap); // the 1x1 monochrome bitmap a new memory DC starts with
		g_defaultBitmap->bits.assign(4, 0);
		g_defaultBitmap->bitmap = {0, 1, 1, 4, 1, 1, g_defaultBitmap->bits.data()};
	}
	// A memory DC's handle is only an identity; its state lives in g_dcs.
	static uintptr_t next = 0x1000;
	HDC dc = reinterpret_cast<HDC>(next += 0x10);
	g_ownDcs.insert(dc);
	g_dcs[dc].bitmap = Handle(g_defaultBitmap);
	return dc;
}

BOOL WINAPI DeleteDC(HDC hdc)
{
	std::lock_guard<std::mutex> guard(g_lock);
	g_dcs.erase(hdc);
	return g_ownDcs.erase(hdc) != 0;
}

HGDIOBJ WINAPI SelectObject(HDC hdc, HGDIOBJ h)
{
	std::lock_guard<std::mutex> guard(g_lock);
	GdiObject* object = Lookup(h);
	if (!object)
		return nullptr;
	DcState& dc = g_dcs[hdc];
	HGDIOBJ& slot = object->kind == GdiObject::Bitmap ? dc.bitmap : dc.font;
	HGDIOBJ previous = slot;
	slot = h;
	// A DC that has never had a font selected reports the system font; a placeholder tells the caller so.
	return previous ? previous : Handle(g_defaultBitmap ? g_defaultBitmap : object);
}

BOOL WINAPI DeleteObject(HGDIOBJ ho)
{
	std::lock_guard<std::mutex> guard(g_lock);
	GdiObject* object = Lookup(ho);
	if (!object)
		return FALSE;
	g_objects.erase(object);
	delete object;
	return TRUE;
}

int WINAPI GetObjectA(HGDIOBJ h, int c, LPVOID pv)
{
	std::lock_guard<std::mutex> guard(g_lock);
	GdiObject* object = Lookup(h);
	if (!object || !pv)
		return 0;
	if (object->kind == GdiObject::Bitmap)
	{
		if (c < (int)sizeof(BITMAP))
			return 0;
		*static_cast<BITMAP*>(pv) = object->bitmap;
		return sizeof(BITMAP);
	}
	if (c < (int)sizeof(LOGFONTA))
		return 0;
	*static_cast<LOGFONTA*>(pv) = object->font;
	return sizeof(LOGFONTA);
}

HFONT WINAPI CreateFontIndirectA(const LOGFONTA* lplf)
{
	std::lock_guard<std::mutex> guard(g_lock);
	GdiObject* object = NewObject(GdiObject::Font);
	object->font = *lplf;
	return reinterpret_cast<HFONT>(object);
}

COLORREF WINAPI SetTextColor(HDC hdc, COLORREF color)
{
	std::lock_guard<std::mutex> guard(g_lock);
	COLORREF previous = g_dcs[hdc].textColor;
	g_dcs[hdc].textColor = color;
	return previous;
}

COLORREF WINAPI SetBkColor(HDC hdc, COLORREF color)
{
	std::lock_guard<std::mutex> guard(g_lock);
	COLORREF previous = g_dcs[hdc].backgroundColor;
	g_dcs[hdc].backgroundColor = color;
	return previous;
}

int WINAPI SetBkMode(HDC hdc, int mode)
{
	std::lock_guard<std::mutex> guard(g_lock);
	int previous = g_dcs[hdc].backgroundMode;
	g_dcs[hdc].backgroundMode = mode;
	return previous;
}

BOOL WINAPI TextOutA(HDC hdc, int x, int y, LPCSTR lpString, int c)
{
	(void)hdc;
	(void)x;
	(void)y;
	(void)lpString;
	(void)c;
	// Used by LHText::DrawSimple (debug overlay text) on the DC of a DirectDraw surface; needs a font rasteriser.
	BW1_UNIMPLEMENTED("TextOutA: GDI text drawing into a DirectDraw surface DC");
}

int WINAPI GetDeviceCaps(HDC hdc, int index)
{
	(void)hdc;
	int width, height, bits;
	GetVirtualDisplayMode(&width, &height, &bits);
	switch (index)
	{
	case HORZRES:
		return width;
	case VERTRES:
		return height;
	case BITSPIXEL:
		return bits;
	case PLANES:
		return 1;
	case LOGPIXELSX:
	case LOGPIXELSY:
		return 96;
	}
	char what[48];
	snprintf(what, sizeof(what), "GetDeviceCaps(%d)", index);
	BW1_UNIMPLEMENTED(what);
}
} // extern "C"
