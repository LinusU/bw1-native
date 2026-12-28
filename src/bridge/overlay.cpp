// What is written on the screen: subtitles, prompts, how the creature is, names. The game's sources
// report it where they draw it, because where it goes and whether it is there at all depends on much
// that only they know. Shadows are left out.
#include "bridge.h"
#include "extra.h"

#include <algorithm>
#include <cstring>

#include "Black/CameraHelpTypes.h"
#include "Black/alexmfc.h"
#include "Black/villagernames.h"
#include "Lionhead/LH3DLib/development/LH3DTech.h"
#include "Lionhead/LH3DLib/development/LH3DText.h"
#include "Lionhead/LH3DLib/development/LHRegion.h"

namespace bw1::bridge
{
namespace
{
// Since the last frame.
std::vector<wire::Line>   lines;
std::vector<wire::Prompt> prompts;
std::vector<wire::Plate>  plates;
std::vector<wire::Label>  labels;
std::vector<wire::Balloon> balloons;
float                     lineEnd;
int                       rows;

template <size_t N> void Copy(uint16_t (&out)[N], const wchar_t* text, size_t count, size_t at = 0)
{
	while (count-- && *text && at + 1 < N)
		out[at++] = *text++;
	out[at] = 0;
}

void Write(const wchar_t* text, size_t count, float x, float y, float size, uint32_t colour, uint32_t align,
           uint32_t style = 0)
{
	if (!(colour >> 24) || !(colour & 0xffffff)) // Unseen, or a shadow.
		return;
	wire::Label label{{}, x, y, size, colour, align, style};
	Copy(label.text, text, count);
	if (std::any_of(label.text, std::end(label.text), [](uint16_t c) { return c > ' '; }))
		labels.push_back(label);
}

uint32_t Between(uint32_t a, uint32_t b, float share)
{
	uint32_t out = 0;
	for (int shift = 0; shift < 32; shift += 8)
	{
		float from = a >> shift & 255, to = b >> shift & 255;
		out |= uint32_t(from + (to - from) * share + .5f) << shift;
	}
	return out;
}

// A plate has one colour, so one that goes over into another is made of several.
void Fill(float left, float top, float right, float bottom, uint32_t from, uint32_t to, bool down = false)
{
	if (right <= left || bottom <= top || !((from | to) >> 24))
		return;
	float start = down ? top : left, length = down ? bottom - top : right - left;
	int   count = from == to ? 1 : int(std::clamp(length, 1.f, 32.f));
	for (int i = 0; i < count; i++)
	{
		float a = start + length * i / count, b = start + length * (i + 1) / count;
		wire::Plate plate{{left, top}, {right, bottom}, Between(from, to, (i + .5f) / count), 0};
		(down ? plate.from[1] : plate.from[0]) = a;
		(down ? plate.to[1] : plate.to[0]) = b;
		plates.push_back(plate);
	}
}

// Direct3D 7 has the middle of a pixel where its number is, and the game draws half a pixel further.
constexpr int kPixel = 1;

uint32_t Faded(unsigned long colour, unsigned long use_alpha)
{
	uint32_t alpha = use_alpha ? SetupThing::DrawAlpha : (colour >> 24 & 255) * SetupThing::DrawAlpha >> 8;
	return (colour & 0xffffff) | alpha << 24;
}
} // namespace

void Word(const wchar_t* word, float x, float width, float y, float size, const LH3DColor& colour,
          const LHRegion& region)
{
	// The game cuts off what is outside of the region.
	if (y + size <= region.start.y || y >= region.end.y)
		return;
	auto   has = [](const wire::Line& line) { return std::find(line.text, std::end(line.text), 0) - line.text; };
	bool   same = !lines.empty() && lines.back().y == y && x >= lineEnd - 1;
	size_t at = 0;
	if (!same)
		lines.push_back({{}, LH3DColor(colour).GetColor(), size, x, y});
	else if (at = has(lines.back()); x > lineEnd + 1 && at + 1 < std::size(lines.back().text))
		lines.back().text[at++] = ' ';
	Copy(lines.back().text, word, wcslen(word), at);
	lineEnd = x + width;
}

void Prompt(const PromptPlace& p, int mode, int button, int mouse, const wchar_t* key, const wchar_t* text, int align,
            int size, unsigned long colour, unsigned long tint)
{
	wire::Prompt q{};
	q.flags = align;
	q.x = p.x;
	q.y = p.y;
	q.left = p.left;
	q.icon = size;
	q.color = colour;
	q.tint = tint;
	if (mode == CH_ANIMTYPE_KEY)
	{
		q.flags = (q.flags & ~KEYALIGN_AT_HAND) | 0x10000;
		q.x = p.icon + p.width;
		if (align & KEYALIGN_AUTO_SIDE)
			q.y += size * .5f;
		q.mouse = CH_MOUSETYPE_NONE;
		Copy(q.text, key, wcslen(key));
	}
	else
	{
		q.mode = mode;
		q.button = button;
		q.mouse = mouse;
		if (text)
			Copy(q.text, text, wcslen(text));
	}
	// The game draws its icons twice in a frame.
	for (auto& old : prompts)
		if (old.flags == q.flags && old.mode == q.mode && old.button == q.button && old.mouse == q.mouse &&
		    old.icon == q.icon && !memcmp(old.text, q.text, sizeof(q.text)) &&
		    ((align & KEYALIGN_AUTO_SIDE) || (old.x == q.x && old.y == q.y)))
		{
			old = q;
			return;
		}
	prompts.push_back(q);
	// The name of a key is its prompt's text, so what the key does becomes a label.
	if (mode == CH_ANIMTYPE_KEY && text)
		Write(text, wcslen(text), p.text, q.y - p.text_size * .5f, p.text_size, colour, 0);
}

void DrawTextA(int x, int y, int width, int justify, wchar_t* text, int size, LH3DColor* colour, int length)
{
	SetupThing::DrawTextA(x, y, width, (TEXTJUSTIFY)justify, text, size, colour, length);
	float scale = SetupThing::adjust(x, y), height = size / scale;
	int   count = length ? length : wcslen(text);
	while (count && (int)SetupThing::Font->GetStringWidth(text, count, height) > width / scale)
		count--;
	Write(text, count, x, y, height, (colour->GetColor() & 0xffffff) | (uint32_t)SetupThing::DrawAlpha << 24,
	      justify == TEXTJUSTIFY_RIGHT ? 1 : justify == TEXTJUSTIFY_CENTRE ? 2 : 0);
}

void DrawBox(int left, int top, int right, int bottom, unsigned long left_top, unsigned long right_top,
             unsigned long right_bottom, unsigned long left_bottom, unsigned long use_alpha, unsigned long adjust)
{
	SetupThing::DrawBox(left, top, right, bottom, left_top, right_top, right_bottom, left_bottom, use_alpha, adjust);
	if (adjust)
	{
		SetupThing::adjust(left, top);
		SetupThing::adjust(right, bottom);
	}
	bool down = left_top == right_top;
	Fill((std::min)(left, right) + kPixel, (std::min)(top, bottom) + kPixel, (std::max)(left, right) + kPixel,
	     (std::max)(top, bottom) + kPixel, Faded(left > right ? right_top : left_top, use_alpha),
	     Faded(down ? left_bottom : left > right ? left_top : right_top, use_alpha), down);
}

void DrawBevBox(int left, int top, int right, int bottom, int style, int thickness, int outline, unsigned long colour)
{
	SetupThing::DrawBevBox(left, top, right, bottom, style, thickness, outline, colour);
	SetupThing::adjust(left, top);
	SetupThing::adjust(right, bottom);
	// Its texture is black there, with an alpha of 191.
	uint32_t alpha = SetupThing::DrawAlpha, black = alpha * 191 / 255 << 24;
	Fill(left + kPixel, top + kPixel, right + kPixel, bottom + kPixel, black, black);
	plates.push_back({{left + 2.f, top + 2.f}, {right - 1.f, bottom - 1.f}, alpha << 24 | 0xffffff, 1});
}

void Paused(const wchar_t* text, float distance, float fade, int middle)
{
	auto& view = LH3DTech::g_info_transform;
	float size = 2 * view.InvHalfTanFovY * view.HalfRes.x / distance;
	Write(text, wcslen(text), view.HalfRes.x, middle - size * .5f, size, uint32_t(fade * 255) << 24 | 0xffffff, 2, 1);
}

void Text(const wchar_t* text, float x, float y, float size, const LH3DColor& colour)
{
	Write(text, wcslen(text), x, y, size, LH3DColor(colour).GetColor(), 0);
}

namespace
{
// GatheringText::DrawBubble() has the numbers.
void Bubble(float left, float top, float right, float bottom, float corner, float tail, uint32_t side, uint32_t colour,
            uint32_t upper, uint32_t more = 0)
{
	if (right <= left || bottom <= top)
		return;
	corner = (std::min)({corner, (right - left) * .5f, (bottom - top) * .5f});
	tail = (std::min)((std::max)(tail, left + corner * 1.8f), right - corner * 1.8f);
	balloons.push_back({{floorf(left) + kPixel, floorf(top) + kPixel},
	                    {floorf(right) + kPixel, floorf(bottom) + kPixel},
	                    corner,
	                    {tail - corner * (side == 2 ? .85f : .15f) + kPixel, bottom - corner * .091f + kPixel},
	                    colour,
	                    upper,
	                    side,
	                    more});
}
} // namespace

void Balloon(float left, float top, float right, float bottom, float corner, float tail, bool tail_on_right,
             unsigned long colour, bool above, bool below)
{
	// They flash.
	bool     seen = GetTickCount() % 750 < 400;
	uint32_t more = (seen && above ? 1 : 0) | (seen && below ? 2 : 0);
	Bubble(left, top, right, bottom, corner, tail, tail_on_right ? 2 : 1, colour, 0, more);
}

void Name(const VillagerName& name)
{
	float    scale = std::clamp(name.Scale, 0.f, 1.f), x = name.ArrowX + kPixel;
	uint32_t shade = uint32_t(scale * VILLAGER_NAME_BUBBLE_ALPHA) << 24;
	float    head = name.ArrowY - VILLAGER_NAME_HEAD_LENGTH + kPixel;
	Bubble(name.Left, name.Top, name.Right, name.Bottom, (name.Bottom - name.Top) * VILLAGER_NAME_CORNER_FRACTION, 0, 0,
	       shade, shade >> 24);
	Fill(x - VILLAGER_NAME_STEM_HALF_WIDTH, int(name.Bottom) + kPixel, x + VILLAGER_NAME_STEM_HALF_WIDTH, head, shade,
	     shade);
	for (int i = 0; i < VILLAGER_NAME_HEAD_LENGTH; i++)
	{
		float half = VILLAGER_NAME_HEAD_HALF_WIDTH * (1 - (i + .5f) / VILLAGER_NAME_HEAD_LENGTH);
		Fill(x - half, head + i, x + half, head + i + 1, shade, shade);
	}
	for (int i = 0; i < name.NumLines; i++)
		Write(name.Lines[i], wcslen(name.Lines[i]), name.Left + name.TextPadding,
		      name.Top + name.TextPadding + i * name.TextSize, name.TextSize,
		      (LH3DColor(name.Color).GetColor() & 0xffffff) | uint32_t(scale * 255) << 24, 0);
}

Rows::Rows() { rows++; }
Rows::~Rows() { rows--; }

void Row(const wchar_t* text, int count, float x, float y, float size, const LH3DColor& top, const LH3DColor& bottom,
         bool centred)
{
	if (rows)
		Write(text, count, x, y, size, Between(LH3DColor(top).GetColor(), LH3DColor(bottom).GetColor(), .5f),
		      centred ? 2 : 0);
}

void Overlay(Packet& p)
{
	p.lines.swap(lines);
	lines.clear();
	p.prompts.swap(prompts);
	prompts.clear();
	p.plates.swap(plates);
	plates.clear();
	p.labels.swap(labels);
	labels.clear();
	p.balloons.swap(balloons);
	balloons.clear();
}
} // namespace bw1::bridge
