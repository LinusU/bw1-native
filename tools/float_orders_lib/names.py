"""Names of functions that are the same on both sides.

MSVC and clang mangle differently, and only MSVC's result type is part of the name. Both are reduced to
Class::name, without the parameters, so overloads share a name: see overloads.py.
"""
import re

# Operators by their letter in MSVC's names. Unary and binary minus have the same one here.
OPERATORS = {
    "pl": "H", "mi": "G", "ml": "D", "dv": "K", "pL": "Y", "mI": "Z", "mL": "X", "dV": "_0", "aS": "4",
    "eq": "8", "ne": "9", "ix": "A", "cl": "R", "ng": "G", "lt": "M", "gt": "O",
}  # fmt: skip


def original_name(mangled):
    """Class::name of a name by MSVC, with C and D for the constructor and the destructor."""
    if mangled.startswith("??"):
        match = re.match(r"\?\?(_?[0-9A-Z])(?:\?\$)?(\w+)@", mangled)
        if not match:
            return mangled + "::x"
        code, scope = match.groups()
        return f"{scope}::" + {"0": "C", "1": "D"}.get(code, "op" + code)
    if match := re.match(r"\?(\w+)@(?:\?\$)?(\w+)?", mangled):
        name, scope = match.groups()
        return f"{scope}::{name}" if scope else name
    return re.sub(r"^[_@]|@\d+$", "", mangled)  # C, with the size of the arguments for __stdcall


def source_name(mangled):
    """Class::name of a name by clang."""
    if not mangled.startswith("_Z"):
        return mangled.lstrip("_")
    position = re.match(r"_ZN[VKO]*|_ZL?", mangled).end()
    parts = []
    while match := re.match(r"\d+", mangled[position:]):
        start = position + match.end()
        position = start + int(match[0])
        parts.append(mangled[start:position])
        if mangled[position : position + 1] == "I":
            position = after_template_arguments(mangled, position)
        if not mangled.startswith("_ZN"):  # what follows is a parameter
            return parts[0]
    rest = mangled[position:]
    if re.match(r"C[12]", rest):
        return parts[-1] + "::C"
    if re.match(r"D[012]", rest):
        return parts[-1] + "::D"
    if match := re.match(rf"({'|'.join(OPERATORS)})E", rest):
        return f"{parts[-1]}::op{OPERATORS[match[1]]}"
    return "::".join(parts[-2:])


def after_template_arguments(mangled, position):
    """Where the template arguments that start at `position` end."""
    depth = 0
    while position < len(mangled):
        if match := re.match(r"L[a-z]n?\d+E", mangled[position:]):  # a number
            position += match.end()
            continue
        if match := re.match(r"\d+", mangled[position:]):
            position += match.end() + int(match[0])
            continue
        if mangled[position] in "INXLJ":
            depth += 1
        elif mangled[position] == "E":
            depth -= 1
        position += 1
        if not depth:
            break
    return position


def original_object(mangled):
    """The name of a variable in the executable."""
    match = re.match(r"_?\?+(\$?\w+)@", mangled)
    return match[1] if match else mangled.lstrip("_")


def source_object(mangled):
    """The name of a variable in the IR, without its class or function."""
    name = mangled.strip('@"')
    if not name.startswith(("_ZZ", "_ZN", "_ZL", "_ZGV")):
        return name.lstrip("_")
    parts = []
    position = len("_Z")
    while position < len(name):
        length = re.match(r"\d+", name[position:])
        start = position + length.end() if length else position
        part = name[start : start + int(length[0])] if length else ""
        if re.fullmatch(r"[A-Za-z_]\w*", part):
            parts.append(part)
            position = start + len(part)
        else:
            position += 1
    return parts[-1] if parts else name.lstrip("_")
