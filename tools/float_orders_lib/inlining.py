"""Inlines what the original's compiler did, although the sources do not say so.

MSVC inlined small static functions on its own. Those have no code of their own in the original, so a static
function that the executable does not know was inlined wherever it is called.
"""
import re

STATIC = re.compile(r"^define internal [^\n]*?@(\"[^\"]+\"|[\w.$-]+)\([^\n]*? #(\d+)[^\n]*\{$", re.MULTILINE)
ATTRIBUTES = re.compile(r"^attributes #(\d+) = \{ (.*) \}$", re.MULTILINE)
FIRST_GROUP = 100000  # for the numbers of new groups of attributes, above those of the compiler


def static_functions(ir):
    """The names of a unit's static functions that are not declared inline."""
    groups = dict(ATTRIBUTES.findall(ir))
    return [name for name, group in STATIC.findall(ir) if "noinline" in groups[group]]


def inline_functions(ir, names):
    """Marks the static functions with these names for inlining."""
    groups = dict(ATTRIBUTES.findall(ir))
    changed = set()

    def definition(match):
        name, group = match.groups()
        if name not in names or "noinline" not in groups[group]:
            return match[0]
        changed.add(group)
        return re.sub(rf" #{group}\b(?=[^#]*$)", f" #{FIRST_GROUP + int(group)}", match[0])

    ir = STATIC.sub(definition, ir)
    for group in sorted(changed, key=int):
        attributes = groups[group].replace("noinline", "alwaysinline")
        ir += f"\nattributes #{FIRST_GROUP + int(group)} = {{ {attributes} }}\n"
    return ir
