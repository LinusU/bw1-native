// What is written on the screen. The game's sources report it where they draw it, because where it
// goes and whether it is there at all depends on much that only they know. Shadows are left out.
#include "bridge.h"
#include "extra.h"

#include <algorithm>
#include <cstring>

#include "Black/CameraHelpTypes.h"
#include "Lionhead/LH3DLib/development/LH3DColor.h"
#include "Lionhead/LH3DLib/development/LHRegion.h"

namespace bw1::bridge
{
namespace
{
// Since the last frame.
std::vector<wire::Line>   lines;
std::vector<wire::Prompt> prompts;
float                     lineEnd;

template <size_t N> void Text(uint16_t (&out)[N], const wchar_t* text, size_t count, size_t at = 0)
{
	while (count-- && *text && at + 1 < N)
		out[at++] = *text++;
	out[at] = 0;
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
		lines.push_back({{}, LH3DColor(colour).GetColor(), size, y});
	else if (at = has(lines.back()); x > lineEnd + 1 && at + 1 < std::size(lines.back().text))
		lines.back().text[at++] = ' ';
	Text(lines.back().text, word, wcslen(word), at);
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
		Text(q.text, key, wcslen(key));
	}
	else
	{
		q.mode = mode;
		q.button = button;
		q.mouse = mouse;
		if (text)
			Text(q.text, text, wcslen(text));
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
}

void Overlay(Packet& p)
{
	p.lines.swap(lines);
	lines.clear();
	p.prompts.swap(prompts);
	prompts.clear();
}
} // namespace bw1::bridge
