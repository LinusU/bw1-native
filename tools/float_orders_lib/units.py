"""Compiles the game's sources once more, to IR for the original's processor.

The values of both sides are told apart by where they are: which stack argument, which offset in an object.
Those are the original's only with its size of pointers and its calling conventions.
"""
import json
import re
import shlex
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

LAUNCHER = "x87_single.py"
TARGET = ["-target", "i386-apple-macosx10.13"]
OPTIONS = [
    "-malign-double",  # as MSVC aligns doubles and 64-bit integers in structures
    "-D__stdcall=",  # some headers leave it out of a declaration, which only matters on this processor
    # Inline functions are marked for inlining and nothing is optimized yet: see ir_reader.py.
    *["-finline-hint-functions", "-O2", "-Xclang", "-disable-llvm-passes"],
    *["-ferror-limit=3", "-S", "-emit-llvm"],
]
WITH_ARGUMENT = {"-arch", "-MT", "-MF", "-o"}


def decomp_folder(build):
    """The checkout of the decompilation that a build uses."""
    cache = (build / "CMakeCache.txt").read_text()
    return Path(re.search(r"^BW1_DECOMP_DIR:\w+=(.*)$", cache, re.MULTILINE)[1])


def build_commands(build):
    """The arguments of every compiler call of a build, from the compiler on."""
    database = build / "compile_commands.json"
    if database.exists():
        return [shlex.split(entry["command"]) for entry in json.loads(database.read_text())]
    listing = subprocess.run(["ninja", "-C", build, "-t", "commands"], check=True, capture_output=True, text=True)
    commands = [shlex.split(line) for line in listing.stdout.splitlines() if " -c " in line]
    return [command[launcher_end(command) :] for command in commands]


def launcher_end(command):
    """Where the compiler is in a command. The compilation database leaves the launcher out, but Ninja needs it."""
    return next((i + 1 for i, argument in enumerate(command) if Path(argument).name == LAUNCHER), 0)


def unit_commands(build, sources):
    """The command for each unit of the game, by a name made from its path below `sources`.

    The rest of the build, such as compat/, has nothing to compare with in the original. Some units are in two
    libraries, with other macros. The table does not know libraries, so the last one stands for both.
    """
    units = {}
    for command in build_commands(build):
        source = Path(command[-1])
        if source.is_relative_to(sources):
            units[str(source.relative_to(sources)).replace("/", "_")] = command
    return units


def ir_command(command, output):
    """The command that writes a unit's IR, from the one that compiles it for this machine."""
    compiler, *arguments = command
    kept = []
    arguments = iter(arguments)
    for argument in arguments:
        if argument in WITH_ARGUMENT:
            next(arguments)
        elif argument != "-MD":
            kept.append(argument)
    return [compiler, *TARGET, *kept, *OPTIONS, "-o", str(output)]


def compile_units(build, sources, folder, jobs):
    """Writes the IR of every unit to `folder`. Returns the files, the largest first."""
    folder.mkdir(parents=True, exist_ok=True)

    def compile_unit(unit):
        name, command = unit
        output = folder / f"{name}.ll"
        result = subprocess.run(ir_command(command, output), cwd=build, capture_output=True, text=True)
        if result.returncode:
            raise RuntimeError(f"Could not compile {name}:\n{result.stderr}")
        return output

    units = unit_commands(build, sources)
    if not units:
        raise ValueError(f"No units of {sources} in {build}")
    with ThreadPoolExecutor(jobs) as pool:
        files = list(pool.map(compile_unit, units.items()))
    # Of an inline function that several units have, the first one is used. The order also keeps the workers
    # that read the files equally busy.
    return sorted(files, key=lambda path: (-path.stat().st_size, path.name))
