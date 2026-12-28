// What is written on the screen. The game's sources report it where they draw it, because where it
// goes and whether it is there at all depends on much that only they know. Shadows are left out.
#include "bridge.h"
#include "extra.h"

#include <algorithm>
#include <cstring>

#include "Lionhead/LH3DLib/development/LH3DColor.h"
#include "Lionhead/LH3DLib/development/LHRegion.h"

namespace bw1::bridge
{
namespace
{
// Since the last frame.
std::vector<wire::Line> lines;
float                   lineEnd;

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

void Overlay(Packet& p)
{
	p.lines.swap(lines);
	lines.clear();
}
} // namespace bw1::bridge
