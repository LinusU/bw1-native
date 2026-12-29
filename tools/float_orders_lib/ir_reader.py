"""Reads the sums, products and sines of the sources from their IR.

LLVM's inliner puts every inline function where it is used, as MSVC did. Its first passes turn variables into
values, and compute equal expressions only once. MSVC does that too, and a part that is used twice is not
reordered with the rest of a sum. After that a function's floating point is followed through its blocks. A
number may pass through memory in between, so what is in there is followed as well.
"""
import math
import re
import struct
import subprocess
from typing import NamedTuple

from .alignment import VARIABLE_SIZE
from .constants import LOCATION, original_factor, source_constants
from .expressions import LEAF, NEGATED_SINE, NEGATION, SINES, Node, chains, constant, leaf, plain, tree_nodes
from .factors import merge_factors
from .inlining import inline_functions, static_functions
from .ir_types import Types, split_list
from .memory import apply_merged, merge_memory, signatures
from .names import source_name, source_object
from .parts import Operation
from .places import source_file

# Every function that the sources have as inline goes to its callers, as in x87_single.py. By itself LLVM leaves
# out those that are only called where the code seldom gets to. The others have the attribute noinline.
PASSES = ["-passes=module(inline),function(sroa,early-cse,simplifycfg)", "-inline-all-viable-calls"]
OPERATIONS = {"fadd": "+", "fsub": "-", "fmul": "*", "fdiv": "/"}
FUNCTIONS = SINES | {"sqrt", "fabs", "fmod"}
# How often the blocks are read at most, to find out what differs between the ways to a block.
ROUNDS = 5
# How far from the end of a block its branch may begin: a switch has a line for each case.
BRANCH_LINES = 40

VALUE = r"%[\w.$\"-]+"
FUNCTION = re.compile(r"^define (.*?)@(\"[^\"]+\"|[\w.$-]+)\(([^\n]*)\{\n(.*?)^\}", re.MULTILINE | re.DOTALL)
FLOATING_POINT = re.compile(r"= f(add|sub|mul|div)|@_?\w*(sin|cos|tan|pow|exp|log)|call .*float @")
LINE = re.compile(rf"  (?:({VALUE}) = )?(.*?)(?:, !dbg !(\d+))?(?:, ![\w.]+ !\d+)*$")
LABEL = re.compile(r"([\w.$\"-]+):")
BRANCH = re.compile(rf"label ({VALUE})")
FRAGMENT = re.compile(rf"#dbg_value\(\w+ ({VALUE}), !(\d+), !DIExpression\((?:DW_OP_LLVM_fragment, (\d+), 32)?\)")
# An object as an argument that clang passes as a pointer to a copy.
COPIED_ARGUMENT = re.compile(rf"#dbg_value\(ptr ({VALUE}), !(\d+), !DIExpression\(DW_OP_deref\)")
NUMBER = re.compile(r"-?[\d.]+(e[+-]?\d+)?$|0x[0-9A-F]+$")
BINARY = re.compile(r"\w+ (?:\w+ )*?(?:float|double) (\S+), (\S+)$")
CAST = re.compile(r"\w+ (?:\w+ )*?(?:float|double) (\S+) to")
LOAD = re.compile(r"load (?:volatile )?(\w+), ptr (.*?)(?:, align \d+)?$")
ADDRESS = re.compile(r"getelementptr (?:inbounds |nuw |nusw )*(.*)$")
CONSTANT_ADDRESS = re.compile(r"getelementptr (?:inbounds |nuw |nusw |inrange\(.*?\) )*\((.*)\)$")
FLOAT_ARGUMENT = re.compile(rf"(?:float|double) (?:\w+ )*({VALUE})")
FLOAT_CALL = re.compile(r"(?:float|double) @([\w.$]+)\((.*?)\)")
# Calls that do not write to the game's memory.
HARMLESS_CALL = re.compile(r"llvm\.|@(sqrtf?|sinf?|cosf?|fabsf?|atan2f?|acosf?|asinf?|_ZNSt3)")
POINTER_ATTRIBUTES = re.compile(
    r"^ptr (?:(?:nonnull|noundef|captures\(none\)|align \d+|dereferenceable\(\d+\)|writeonly|readonly) )*"
)
INCOMING = re.compile(r"\[ (\S+), ")
FLOAT_CHOICE = re.compile(r"phi (float|double)|select .* (float|double) ")


def with_places(tree):
    """The tree with the place of each operation instead of its node."""
    return tree if isinstance(tree, int) else Operation(with_places(tree[0]), with_places(tree[1]), tree[2].place)


class SourceChain(NamedTuple):
    """A sum or product of three operands or more: see Chain in expressions.py."""

    kind: str
    operands: list
    signs: list
    order: tuple  # as a tree of operand numbers
    places: frozenset  # of its operations
    sites: Operation = None  # the same tree with the place of each operation


class SourceSine(NamedTuple):
    """A call whose result may keep all bits of the FPU."""

    function: str
    signature: str  # "call" for one of the game's own functions
    place: tuple


class SourceFunction(NamedTuple):
    name: str
    chains: list
    sines: list


class Pointer(NamedTuple):
    """An address: a constant offset from a base.

    The base is "s" and the name of a variable on the stack, "g:" and the name of a global one, "a" for the
    arguments, or "m" and anything for another object. `index` names what varies, if anything does.
    """

    base: str
    offset: int
    index: str = ""

    @property
    def on_stack(self):
        return self.base[0] == "s"

    @property
    def varies(self):
        return self.index != ""

    def moved(self, offset, indices=""):
        return Pointer(self.base, self.offset + offset, self.index + indices)

    def object_leaf(self):
        """The value there, if it is not on the stack."""
        if self.base == "a":
            return leaf(f"a{self.offset:x}")
        name = "m" if self.base[0] == "m" else self.base
        return leaf(f"{name}{'*' if self.varies else ''}+{self.offset & 0xFFFFFFFF:x}")

    def merged_leaf(self):
        """The value there, if it depends on the way."""
        return leaf(f"u@{self.offset:x}") if self.on_stack else self.object_leaf()

    def copied_leaf(self):
        """The value there, if it was copied as an integer. Only a global object is told from others then."""
        if self.on_stack:
            return leaf(f"s@{self.offset:x}")
        return (self if self.base[0] == "g" else Pointer("m", self.offset)).object_leaf()


def number_text(text):
    """The signature of a constant of the IR."""
    if text.startswith("0x"):
        return constant(struct.unpack(">d", bytes.fromhex(text[2:].zfill(16)))[0])
    return constant(float(text))


class Unit:
    """What the functions of a unit refer to."""

    def __init__(self, ir, returning):
        self.ir = ir
        self.returning = returning  # the names of the functions whose results keep all bits
        self.types = Types(ir)
        location = (
            r"^!(\d+) = (?:distinct )?!DILocation\(line: (\d+), column: (\d+), scope: !(\d+)(?:, inlinedAt: !(\d+))?"
        )
        self.locations = {m[1]: m.groups()[1:] for m in re.finditer(location, ir, re.MULTILINE)}
        scope = r"^!(\d+) = (?:distinct )?!DI(?:Subprogram|LexicalBlock\w*)\(.*?file: !(\d+)"
        self.scopes = {m[1]: m[2] for m in re.finditer(scope, ir, re.MULTILINE)}
        file = r'^!(\d+) = !DIFile\(filename: "([^"]*)"'
        self.files = {m[1]: source_file(m[2]) for m in re.finditer(file, ir, re.MULTILINE)}
        value = r"^(@[\w.$\"?]+) = .*constant (?:float|double) ([\w.+\-]+)"
        self.constants = {m[1]: number_text(m[2]) for m in re.finditer(value, ir, re.MULTILINE)}
        self.places = {}

    def place(self, debug):
        """Where an instruction is in the sources: see places.py."""
        if debug not in self.places:
            steps = []
            location = debug
            while location in self.locations:
                line, column, scope, location = self.locations[location]
                steps.append((self.files.get(self.scopes.get(scope), "?"), int(line), int(column)))
            self.places[debug] = tuple(steps)
        return self.places[debug]

    def size(self, debug):
        """How many bytes a variable has, by what describes it for a debugger."""
        while True:
            start = self.ir.index(f"\n!{debug} = ") + 1
            entry = self.ir[start : self.ir.index("\n", start)]
            if size := re.search(r"[(,] ?size: (\d+)", entry):
                return int(size[1]) // 8
            debug = re.search(r"[(,] ?(?:type|baseType): !(\d+)", entry)[1]


class FunctionReader:
    """Follows the numbers of one function."""

    def __init__(self, unit, match):
        self.unit = unit
        head, self.name, rest, body = match.groups()
        self.arguments = {}  # their values
        self.argument_pointers = {}
        self.read_parameters(head, split_list(rest[: end_of_list(rest)]), dict(COPIED_ARGUMENT.findall(body)))
        self.variables = {}  # the addresses of the function's variables
        # For the parts of a structure: the address that a value belongs to.
        self.fragments = {}
        for value, variable, bits in FRAGMENT.findall(body):
            self.fragments.setdefault(value, self.variable(variable) + int(bits) // 8 if bits else None)
        self.blocks = split_blocks(body)
        self.successors = {
            name: set(BRANCH.findall(" ".join(lines[-BRANCH_LINES:]))) for name, lines in self.blocks
        }
        self.merged = {name: {} for name, _ in self.blocks}

    def variable(self, name):
        """The address of a variable on the stack. They are so far apart that any part of one tells which it is."""
        return self.variables.setdefault(name, len(self.variables) * VARIABLE_SIZE)

    def read_parameters(self, head, parameters, copied):
        """Gives each argument its offset on the stack, from the first one.

        MSVC has all objects there. For those in `copied`, clang has the address there: see COPIED_ARGUMENT.
        """
        method = re.match(r"_ZNK?\d", self.name) and not re.search("x86_(fast|std)callcc", head)
        offset = 0
        for number, parameter in enumerate(parameters):
            words = parameter.split()
            name = words[-1] if words[-1].startswith("%") else f"%{number}"
            self.argument_pointers[name] = Pointer("m" + name, 0)
            if "inreg" in words:
                self.arguments[name] = leaf("i")
                continue
            if number == 0 and method and "nonnull" in parameter:
                continue  # this, which is in ecx
            self.arguments[name] = leaf(f"a{offset:x}")
            if structure := re.search(r"byval\((.*?)\)", parameter):
                self.argument_pointers[name] = Pointer("a", offset)
                offset += self.unit.types.layout(structure[1]).size
            elif name in copied:
                self.argument_pointers[name] = Pointer("a", offset)
                offset += self.unit.size(copied[name])
            else:
                offset += 8 if words[0] in ("double", "i64") else 4

    def read(self):
        for _ in range(ROUNDS):
            if not self.merge_blocks(*self.read_blocks()):
                break
        self.roots += [value for value in self.values.values() if value.operation != LEAF]
        found = sorted(chains(self.roots, self.moments), key=lambda chain: chain.node.serial)
        sums = [
            SourceChain(
                *chain[:3],
                plain(chain.tree),
                frozenset(node.place for node in tree_nodes(chain.tree)),
                with_places(chain.tree),
            )
            for chain in found
        ]
        # A conversion to float is the same node under another name.
        nodes = {id(value): value for value in self.values.values() if value.operation in SINES}
        sines = {node.serial: SourceSine(node.operation, node.signature(), node.place) for node in nodes.values()}
        return SourceFunction(self.name, sums, [sine for _, sine in sorted((sines | self.calls).items())])

    def read_blocks(self):
        """Reads each block once. Returns the memory at the start of each, as signatures, and at the end."""
        self.values = dict(self.arguments)
        self.pointers = dict(self.argument_pointers)
        self.integers = {}  # the numbers that were loaded as integers, to copy them
        self.roots = []
        self.calls = {}  # of functions that return all bits, by the serial number of the result
        self.moments = []  # see chains()
        starts, ends = {}, {}
        for name, lines in self.blocks:
            self.moments.append(next(Node.serials))
            before = next((block for block in ends if name in self.successors[block]), None)
            self.memory = {} if before is None else dict(ends[before])
            apply_merged(self.memory, self.merged[name], Pointer.merged_leaf)
            starts[name] = signatures(self.memory)
            for line in lines:
                self.read_line(line)
            ends[name] = self.memory
            self.roots += [value for value in self.memory.values() if value.operation != LEAF]
        return starts, ends

    def merge_blocks(self, starts, ends):
        """Notes where the end of a block does not agree with the start of the next. Returns whether any is new."""
        changes = [
            merge_memory(self.merged[following], memory, starts[following])
            for block, memory in ends.items()
            for following in self.successors[block]
        ]
        return any(changes)

    def value(self, text):
        text = text.strip()
        if text in self.values:
            return self.values[text]
        return leaf(number_text(text) if NUMBER.match(text) else "u")

    def pointer(self, text):
        text = text.strip()
        if text in self.pointers:
            return self.pointers[text]
        if text.startswith("@"):
            return Pointer("g:" + source_object(text), 0)
        if match := CONSTANT_ADDRESS.match(text):
            return self.indexed(match[1])
        return Pointer("m" + text, 0)

    def indexed(self, arguments):
        """The pointer that getelementptr makes from a type, a pointer and indices."""
        name, start, *indices = split_list(arguments)
        offset, varies = self.unit.types.offset(name, indices)
        return self.pointer(start.removeprefix("ptr ")).moved(offset, f"[{name} {indices}]" if varies else "")

    def use(self, values):
        """Keeps values as results of the function, for example because they are compared."""
        self.roots += [self.values[value] for value in values if value in self.values]

    def read_line(self, line):
        match = LINE.match(line)
        if not match:
            return
        name, body, debug = match.groups()
        if name:
            self.read_definition(name, body, debug)
        elif body.startswith("store "):
            self.read_store(*split_list(body.removeprefix("store "))[:2])
        elif "llvm.memcpy" in body:
            self.read_copy(*split_list(re.search(r"\((.*)\)", body)[1])[:3])
        elif "llvm.lifetime" in body:
            pass
        elif body.startswith(("ret float", "ret double")):
            self.use([body.split()[-1]])
        elif "call" in body or "invoke" in body:
            if "llvm." not in body:
                self.forget(body)
            self.use(FLOAT_ARGUMENT.findall(body))

    def read_store(self, stored, target):
        kind, value = stored.removeprefix("volatile ").split()[0], stored.split()[-1]
        target = self.pointer(target.split(" ", 1)[1])
        floating = kind in ("float", "double")
        if floating and value in self.values:
            self.roots.append(self.values[value])
            self.values[value].stores += not target.on_stack
            self.values[value].home = self.values[value].home or target.merged_leaf().text.replace("u@", "s@")
        if target.varies and target.on_stack:
            self.forget_object(target.base)
            self.forget_shared()
        if floating:
            self.memory[target] = self.value(value)
        elif kind == "i32" and value in self.integers:
            self.memory[target] = self.integers[value]
        else:
            self.memory.pop(target, None)

    def read_copy(self, target, start, size):
        """A structure that is copied to a variable of the function."""
        target, start = (self.pointer(POINTER_ATTRIBUTES.sub("", text)) for text in (target, start))
        size = size.split()[-1]
        if not target.on_stack or not size.isdigit():
            return
        for offset in range(0, int(size), 4):
            here = start.moved(offset)
            value = self.memory.get(here) or here.copied_leaf()
            if start.on_stack:
                self.memory[here] = value
            self.memory[target.moved(offset)] = value

    def forget(self, call):
        """What a function may write to: the variables it gets a pointer to, and all that is not on the stack."""
        self.moments.append(next(Node.serials))
        for value in re.findall(VALUE, call):
            if value in self.pointers and self.pointers[value].on_stack:
                self.forget_object(self.pointers[value].base)
        self.forget_shared()

    def forget_object(self, base):
        self.memory = {pointer: value for pointer, value in self.memory.items() if pointer.base != base}

    def forget_shared(self):
        self.memory = {pointer: value for pointer, value in self.memory.items() if pointer.on_stack}

    def read_definition(self, name, body, debug):
        operation = body.split()[0]
        if operation in OPERATIONS:
            if match := BINARY.match(body):
                operands = map(self.value, match.groups())
                self.values[name] = Node(OPERATIONS[operation], *operands, place=self.unit.place(debug))
        elif operation == "fneg":
            operand = self.value(body.split()[-1])
            self.values[name] = Node(NEGATION, operand, place=self.unit.place(debug))
            if operand.operation in SINES or operand.serial in self.calls:
                negated = SourceSine(NEGATED_SINE, operand.signature(), self.unit.place(debug))
                self.calls[self.values[name].serial] = negated
        elif operation in ("fpext", "fptrunc"):
            self.values[name] = self.value(CAST.match(body)[1])
        elif operation in ("sitofp", "uitofp"):
            self.values[name] = leaf("i")
        elif operation == "alloca":
            self.pointers[name] = Pointer("s" + name, self.variable(name))
        elif operation == "load":
            self.read_load(name, body)
        elif operation == "getelementptr":
            self.pointers[name] = self.indexed(ADDRESS.match(body)[1])
        elif operation == "invoke" or "call" in body.split()[:3]:
            self.read_call(name, body, debug)
        elif operation in ("fcmp", "fptosi", "fptoui"):
            self.use(re.findall(VALUE, body))
        elif operation in ("select", "phi"):
            self.use(re.findall(VALUE, body))
            self.pointers[name] = Pointer("m" + name, 0)
            if FLOAT_CHOICE.match(body):
                self.values[name] = self.chosen(name, INCOMING.findall(body) if operation == "phi" else [])

    def read_load(self, name, body):
        match = LOAD.match(body)
        kind, source = match.groups() if match else ("", "")
        if kind not in ("float", "double"):
            self.pointers[name] = Pointer("m" + name, 0)
            if kind == "i32" and "volatile" not in body:
                pointer = self.pointer(source)
                self.integers[name] = self.memory.get(pointer) or pointer.copied_leaf()
            return
        pointer = self.pointer(source)
        if source in self.unit.constants:
            self.values[name] = leaf(self.unit.constants[source])
        elif pointer.on_stack:
            self.values[name] = self.memory.setdefault(pointer, leaf(f"s@{pointer.offset:x}"))
        else:
            self.values[name] = self.memory.setdefault(pointer, pointer.object_leaf())

    def read_call(self, name, body, debug):
        if not HARMLESS_CALL.search(body):
            self.forget(body)
        self.pointers[name] = Pointer("m" + name, 0)
        if match := FLOAT_CALL.search(body):
            called, arguments = match.groups()
            arguments = [self.value(argument.split()[-1]) for argument in split_list(arguments)]
            place = self.unit.place(debug)
            if (function := library_function(called)) in FUNCTIONS:
                self.values[name] = Node(function, *arguments[:2], place=place)
                return
            result = self.values[name] = leaf("call")
            if source_name(called) in self.unit.returning:
                self.calls[result.serial] = SourceSine(source_name(called), "call", place)
        self.use(FLOAT_ARGUMENT.findall(body))

    def chosen(self, name, incoming):
        """The value of a phi or select: known if it is the same from everywhere."""
        signatures = set()
        for value in incoming:
            if value in self.values:
                signatures.add(self.values[value].signature())
            else:
                signatures.add(number_text(value) if value[0] in "-0123456789" else "?")
        if len(signatures) == 1 and incoming[0] in self.values:
            return self.values[incoming[0]]
        offset = self.fragments.get(name)
        return leaf("u" if offset is None else f"u@{offset:x}")


def library_function(name):
    """The C function that a call is of, if it is one. Clang has intrinsics for some, and C an f for float."""
    return source_object(name) if name.startswith("_Z") else re.sub(r"^llvm\.|\.f\d+$|f$", "", name)


def end_of_list(text):
    """Where the bracket is closed that was opened just before the text."""
    depth = 1
    for end, character in enumerate(text):
        depth += {"(": 1, ")": -1}.get(character, 0)
        if not depth:
            return end
    return len(text)


def split_blocks(body):
    """The lines of each block, by the name that branches have for it. There are none to the first."""
    blocks = [("", [])]
    for line in body.split("\n"):
        if match := LABEL.match(line):
            blocks.append(("%" + match[1], []))
        else:
            blocks[-1][1].append(line)
    return blocks


def read_unit(path, opt, returning, originals):
    """What a unit has for the table: its functions, the constants of all of them by name, the functions that the
    original inlined on its own, which are those that are not known in the executable, and the factors that it merged.

    originals has the constants of the executable's functions."""
    # An inline function keeps its own body as well: the original may have called it.
    ir = path.read_text().replace("\ndefine linkonce_odr ", "\ndefine weak_odr ")
    # The names of static functions in C libraries are not known in the first place.
    inlined = [name for name in static_functions(ir) if name.startswith("_Z") and source_name(name) not in originals]
    ir = inline_functions(ir, inlined)
    result = subprocess.run([opt, *PASSES, "-S", "-", "-o", "-"], input=ir, capture_output=True, text=True)
    if result.returncode:
        raise RuntimeError(f"Could not inline the functions of {path.name}:\n{result.stderr}")
    unit = Unit(result.stdout, returning)
    # Also before the inlining, after which LLVM has computed what is known, such as the sine of a constant, and
    # has made one of what is there twice.
    before = Unit(ir, returning)
    constants = [
        *read_constants(unit, FUNCTION.finditer(result.stdout)),
        *read_constants(before, FUNCTION.finditer(ir)),
    ]
    factors = set()
    for match in FUNCTION.finditer(ir):
        with_original_factors(before, match, originals, factors)
    text = FUNCTION.sub(lambda match: with_original_factors(unit, match, originals, factors), result.stdout)
    matches = [match for match in FUNCTION.finditer(text) if FLOATING_POINT.search(match[4])]
    functions = [FunctionReader(unit, match).read() for match in matches]
    return [function for function in functions if function.chains or function.sines], constants, inlined, factors


def with_original_factors(unit, match, originals, found):
    """A function with the factors merged that the original has as one. All that were looked for are added to found."""
    constants = originals.get(source_name(match[2].strip('"')))

    def merged(debug, factors):
        location = LOCATION.search(debug)
        place = unit.place(location[1])[:1] if location else None
        if not place:
            return None
        factor = original_factor(factors, constants)
        found.add((place, math.prod(factors), factor))
        return factor

    return match[0] if constants is None else "\n".join(merge_factors(match[0].split("\n"), merged))


def read_constants(unit, matches):
    return [(source_name(match[2].strip('"')), source_constants(unit, match[4])) for match in matches]
