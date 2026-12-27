"""Sizes and offsets of the types of LLVM's IR, as they are on a 32-bit processor with MSVC's alignment."""
import re
from typing import NamedTuple

SCALARS = {"i1": 1, "i8": 1, "i16": 2, "i32": 4, "i64": 8, "float": 4, "double": 8, "ptr": 4, "x86_fp80": 16}
LARGEST_ALIGNMENT = 8


def split_list(text):
    """The items of a list, which may have brackets with commas inside."""
    items = []
    depth = 0
    item = ""
    for character in text:
        if character in "([{<":
            depth += 1
        elif character in ")]}>":
            depth -= 1
        if character == "," and not depth:
            items.append(item.strip())
            item = ""
        else:
            item += character
    if item.strip():
        items.append(item.strip())
    return items


class Layout(NamedTuple):
    size: int
    alignment: int
    members: list = None  # of a structure: the offset and type of each
    element: str = None  # of an array: the type


class Types:
    """The layouts of a unit's types."""

    def __init__(self, ir):
        definition = r"^(%[\w.\":<>, *&()\-]+?) = type (.*)$"
        self.definitions = {m[1]: m[2] for m in re.finditer(definition, ir, re.MULTILINE)}
        self.layouts = {}

    def layout(self, name):
        if name not in self.layouts:
            self.layouts[name] = self.compute_layout(name)
        return self.layouts[name]

    def compute_layout(self, name):
        if name in SCALARS:
            return Layout(SCALARS[name], min(SCALARS[name], LARGEST_ALIGNMENT))
        if name.startswith("%"):
            definition = self.definitions.get(name, "opaque")
            return Layout(0, 1, []) if definition == "opaque" else self.layout(definition)
        if match := re.match(r"\[(\d+) x (.*)\]$", name):
            element = self.layout(match[2])
            return Layout(int(match[1]) * element.size, element.alignment, element=match[2])
        if name.startswith("<{"):
            return self.structure(split_list(name[2:-2]), packed=True)
        if name.startswith("{"):
            return self.structure(split_list(name[1:-1]), packed=False)
        if match := re.match(r"<(\d+) x (.*)>$", name):
            size = int(match[1]) * self.layout(match[2]).size
            return Layout(size, size, element=match[2])
        return Layout(4, 4)

    def structure(self, types, packed):
        size, alignment, members = 0, 1, []
        for member in types:
            layout = self.layout(member)
            if not packed:
                size = aligned(size, layout.alignment)
                alignment = max(alignment, layout.alignment)
            members.append((size, member))
            size += layout.size
        return Layout(aligned(size, alignment), alignment, members)

    def offset(self, name, indices):
        """What getelementptr adds for these indices: the constant part, and whether there is another one."""
        offset, varies = 0, False
        for step, index in enumerate(indices):
            index = index.split()[-1]
            number = int(index) if re.fullmatch(r"-?\d+", index) else None
            layout = self.layout(name)
            if step and layout.members is not None:
                start, name = layout.members[number]
                offset += start
                continue
            if step:
                name = layout.element
                layout = self.layout(name)
            if number is None:
                varies = True
            else:
                offset += number * layout.size
        return offset, varies


def aligned(offset, alignment):
    return (offset + alignment - 1) // alignment * alignment
