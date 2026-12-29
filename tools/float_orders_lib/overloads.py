"""Finds which of the original's functions one of the sources is.

They are found by their name without the parameters: see names.py. Where several have it, as overloads or as a
template with other arguments, the whole of their names tells which one it is.
"""
import re
import subprocess
from collections import defaultdict

from .names import original_name, source_name

# What only MSVC's names have.
LEFT_OUT = re.compile(r"\b(public|protected|private): |\b(struct|class|union|enum|__cdecl|__stdcall|__thiscall|__fastcall) |__cdecl(?=\*)")


def signature(name):
    """The scope, name, template arguments and parameters of a demangled function, without spaces."""
    name = LEFT_OUT.sub("", name).replace("(void)", "()").replace("<false>", "<0>").replace("<true>", "<1>")
    end = name.rfind(")")
    depth = 0
    for start in range(end, -1, -1):
        depth += {")": 1, "(": -1}.get(name[start], 0)
        if not depth:
            break
    function = name[:start]
    while (shorter := re.sub(r"<([^<> ]*) ([^<>]*)>", r"<\1\2>", function)) != function:
        function = shorter
    return (function.split(" ")[-1] + name[start : end + 1]).replace(" ", "")


def demangle(command, names):
    """What one of LLVM's demanglers writes for these names."""
    return subprocess.run(command, input="".join(f"{name}\n" for name in names), capture_output=True, text=True).stdout


def original_signatures(tool, names):
    """The signature of each name by MSVC. The tool writes every name, what it stands for, and an empty line."""
    found = [entry.split("\n") for entry in demangle([tool], names).split("\n\n")]
    return {entry[0]: signature(entry[1]) for entry in found if len(entry) > 1}


def source_signatures(tool, names):
    return dict(zip(names, map(signature, demangle([tool, "-n"], names).splitlines())))


def find_originals(units, originals, tools):
    """The original's functions that each function of the sources may be, by its mangled name.

    `tools` is the folder with LLVM's programs.
    """
    named = defaultdict(list)
    for original in originals:
        named[original_name(original.name)].append(original)
    functions = {function.name: named.get(source_name(function.name), []) for unit in units for function in unit}
    several = [name for name, found in functions.items() if len(found) > 1]
    theirs = original_signatures(tools / "llvm-undname", {o.name for name in several for o in functions[name]})
    for name, own in source_signatures(tools / "llvm-cxxfilt", several).items():
        functions[name] = [o for o in functions[name] if theirs.get(o.name) == own] or functions[name]
    return functions
