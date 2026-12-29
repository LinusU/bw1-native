"""Reads the sums, products and sines of the original from its machine code.

A function is run with symbols for its values. The FPU's stack, the integer registers and memory are followed
through the blocks, like the IR in ir_reader.py, so that both sides make the same signatures.

A sine and its like leaves a number with all bits in the FPU. MSVC uses that in some places, and in others
the float that it stored first. A function that returns such a number leaves it in the FPU as well, so its
callers have the same choice.
"""
import math
import re
import struct
from typing import NamedTuple

from capstone import x86

from .executable import CONSTANT_ADDRESSES, block_order, split_blocks
from .expressions import LEAF, NEGATED_SINE, NEGATION, ROUNDED, SINES, Node, chains, constant, leaf, normalized, plain
from .memory import apply_merged, merge_memory, signatures

# How often the blocks are read at most, to find out what differs between the ways to a block.
ROUNDS = 6
# What happens to a number with all bits.
USED = "used"
STORED = "stored"
RETURNED = "returned"

REGISTERS = {
    getattr(x86, f"X86_REG_{name.upper()}"): name for name in ("eax", "ebx", "ecx", "edx", "esi", "edi", "ebp", "esp")
}
STACK = "S"  # the base of the stack's addresses, whose offset 0 is the return address
FRAME = 0x8000  # added to the offsets of local variables, which are negative
LONGEST_BASE = 60  # for an address that was found by following pointers: in a loop it would grow forever

FUNCTIONS = {"fsqrt": "sqrt", "fsin": "sin", "fcos": "cos", "fabs": "fabs", "frndint": "rnd"}
CONSTANTS = {"fld1": "c1", "fldz": "c0", "fldpi": "c3.14159"}
ARITHMETIC = re.compile(r"f(i?)(add|sub|mul|div)(r?)(p?)$")
OPERATIONS = {"add": "+", "sub": "-", "mul": "*", "div": "/"}
COMPARISON = re.compile(r"f(u?com(i|p|pp|ip)?|tst)$")
CONTROL = {"fnstsw", "fnstcw", "fldcw", "fwait", "fnop", "fnclex", "fstcw", "fstsw"}
# The runtime library's functions that MSVC calls for pow() and others. Their arguments are in the FPU.
INTRINSIC = re.compile(r"_*CI(\w+)")
TWO_ARGUMENTS = {"pow", "atan2", "fmod"}
# In a mangled name, the type float or double after the access and the calling convention.
RETURNS_FLOAT = re.compile(r"@@\w*?[QUIAEMS][A-Z]*?[AEGI](M|N)")


class OriginalChain(NamedTuple):
    """A sum or product of three operands or more: see Chain in expressions.py."""

    kind: str
    operands: list
    signs: list
    order: tuple  # as a tree of operand numbers
    address: int


class OriginalSine(NamedTuple):
    """A number with all bits, by the instruction or call it is from."""

    address: int
    function: str
    signature: str  # "call" for one of the game's own functions
    uses: frozenset


class Location(NamedTuple):
    """An address or integer: a constant offset from a base.

    The base is "" for a constant, or a text for what a register had at some point. It ends with "*" if an
    index varies.
    """

    base: str
    offset: int

    @property
    def varies(self):
        return self.base.endswith("*")


class State:
    """What is known at one point of a function."""

    def __init__(self, registers):
        self.registers = registers
        self.fpu = []  # st(0) first
        self.after_switch = False  # what the FPU had before that is not known
        self.memory = {}
        self.escaped = 0  # the lowest address of a local variable that others may know
        self.copies = {}  # numbers that were loaded as integers, by the base of the register
        self.pushed = 0  # bytes since the last call

    def copy(self):
        state = State(dict(self.registers))
        state.fpu = list(self.fpu)
        state.after_switch = self.after_switch
        state.memory = dict(self.memory)
        state.escaped = self.escaped
        state.copies = dict(self.copies)
        state.pushed = self.pushed
        return state


class Merged:
    """What depends on the way to a block."""

    def __init__(self):
        self.registers = set()
        self.fpu = set()  # as numbers from the last one, st(depth - 1), which is 1
        self.depth = 0
        self.memory = {}  # see merge_memory


def padded(numbers, depth, missing):
    """The FPU's numbers with those that are missing at the top."""
    return [missing] * (depth - len(numbers)) + numbers


def merge_state(merged, end, start):
    """Does what merge_memory does, for the registers as well.

    If the FPU has more numbers on one way, a call on the other one left its result there. That is not known of
    a virtual function.
    """
    registers, fpu, after_switch, memory = start
    differing = {name for name, value in registers.items() if name != "esp" and value != end.registers[name]}
    numbers = [value.signature() for value in end.fpu]
    depth = 0 if after_switch or end.after_switch else max(len(fpu), len(numbers))
    fpu, numbers = padded(fpu, depth, "call"), padded(numbers, depth, "call")
    ways = zip(range(len(fpu), 0, -1), fpu, numbers)
    differing_numbers = {number for number, here, there in ways if here not in ("u", there)}
    changed = not (differing <= merged.registers and differing_numbers <= merged.fpu and depth <= merged.depth)
    merged.registers |= differing
    merged.fpu |= differing_numbers
    merged.depth = max(merged.depth, depth)
    return merge_memory(merged.memory, end.memory, memory) or changed


class FunctionReader:
    """Runs one function."""

    def __init__(self, executable, address, returning):
        self.executable = executable
        self.entry = address
        self.returning = returning  # the names of the functions whose results keep all bits
        instructions = executable.instructions(address)
        self.computes = any(i.mnemonic.startswith("f") for i in instructions.values())
        self.blocks, self.successors = split_blocks(instructions, address)
        self.signatures = {}  # of each sine, by its address and function
        self.uses = {}

    def read(self):
        """The function's chains and sines, by address."""
        if not self.computes:
            return [], []
        self.merged = {block: Merged() for block in self.blocks}
        order = block_order(self.blocks, self.successors, self.entry)
        for _ in range(ROUNDS):
            if not self.merge_blocks(*self.read_blocks(order)):
                break
        found = [
            OriginalChain(kind, operands, signs, normalized(plain(tree)), node.place)
            for kind, operands, signs, tree, node in chains(self.roots, self.moments)
        ]
        sines = [
            OriginalSine(*sine, self.signatures[sine], frozenset(uses)) for sine, uses in sorted(self.uses.items())
        ]
        return sorted(found, key=lambda chain: chain.address), sines

    def read_blocks(self, order):
        """Reads each block once. Returns what is known at the start of each, as signatures, and at the end."""
        self.roots = []
        self.moments = []  # see chains()
        starts, ends = {}, {}
        for block in order:
            self.moments.append(next(Node.serials))
            self.state = self.start_of_block(block, ends)
            starts[block] = (
                dict(self.state.registers),
                [value.signature() for value in self.state.fpu],
                self.state.after_switch,
                signatures(self.state.memory),
            )
            self.read_block(self.blocks[block])
            ends[block] = self.state
            self.roots += self.state.fpu
            self.roots += [value for value in self.state.memory.values() if value.operation != LEAF]
        return starts, ends

    def start_of_block(self, block, ends):
        before = next((other for other in ends if block in self.successors[other]), None)
        if block == self.entry:
            state = State({name: Location(name, 0) for name in REGISTERS.values()})
            state.registers["esp"] = Location(STACK, 0)
        elif before is not None:
            state = ends[before].copy()
        else:
            # Only a switch's table leads here. The stack is as after the function's first block.
            state = State({name: Location(f"{name}.{block:x}", 0) for name in REGISTERS.values()})
            state.registers["esp"] = ends[self.entry].registers["esp"]
            state.after_switch = True
        merged = self.merged[block]
        for name in merged.registers:
            state.registers[name] = Location(f"{name}.{block:x}", 0)
        state.fpu = padded(state.fpu, merged.depth, leaf("call"))
        for number in merged.fpu:
            index = len(state.fpu) - number
            if index >= 0:
                state.fpu[index] = leaf("u")
                state.fpu[index].ways = self.sines_before(block, index, ends)
        apply_merged(state.memory, merged.memory, self.merged_value)
        return state

    def sines_before(self, block, index, ends):
        """The sines that a register may have at the start of a block, of the ways there that were read."""
        states = [state for other, state in ends.items() if block in self.successors[other]]
        numbers = [state.fpu[index] for state in states if index < len(state.fpu)]
        return tuple(dict.fromkeys(sine for number in numbers for sine in number.ways or [number] if self.with_bits(sine)))

    def merged_value(self, location):
        base, offset = location
        if base == STACK:
            return leaf(f"u@{offset + FRAME:x}")
        return leaf(f"m+{offset & 0xFFFFFFFF:x}" if base else self.executable.global_value(offset & 0xFFFFFFFF))

    def merge_blocks(self, starts, ends):
        """Notes where the end of a block does not agree with the start of the next. Returns whether any is new."""
        changes = [
            merge_state(self.merged[following], state, starts[following])
            for block, state in ends.items()
            for following in self.successors[block]
            if following in starts
        ]
        return any(changes)

    # Operands

    def location(self, operand):
        """The address of an operand in memory."""
        memory = operand.mem
        base, offset = Location("", 0)
        if memory.base:
            base, offset = self.state.registers[REGISTERS[memory.base]] if memory.base in REGISTERS else ("?", 0)
        offset += memory.disp
        if memory.index:
            base = base + "*" if base else "g*"
        return Location(base, offset)

    def load(self, operand):
        """The number in memory. It has the same node each time, until something else is stored there."""
        location = self.location(operand)
        base, offset = location
        if location in self.state.memory:
            return self.state.memory[location]
        address = offset & 0xFFFFFFFF
        if not base:
            if address in CONSTANT_ADDRESSES:
                return leaf(self.executable.constant(address, operand.size))
            return leaf(self.executable.global_value(address))
        if base == "g*":
            return leaf(self.executable.global_value(address) + "*")
        indexed = self.executable.indexed_global(address) if not base.startswith(STACK) else None
        if location.varies:
            return leaf(indexed or f"m*+{address:x}")
        if base != STACK:
            value = leaf(indexed or f"m+{address:x}")
        else:
            value = leaf(f"a{offset - 4:x}" if offset >= 4 else f"s@{offset + FRAME:x}")
        self.state.memory[location] = value
        return value

    def load_integer(self, operand):
        base, offset = self.location(operand)
        return leaf(f"i@{offset & 0xFFFF:x}" if base == STACK else "i")

    def number(self, index):
        """The number in st(index). What is not known to be there is the result of a call."""
        while len(self.state.fpu) <= index:
            self.state.fpu.append(self.missing())
        return self.state.fpu[index]

    def missing(self):
        """The number below those that are known: the result of the last call, unless one of them is."""
        result = leaf("call")
        if any("call" in number.signature() for number in self.state.fpu):
            result.latest = math.inf
        return result

    def pop(self):
        return self.state.fpu.pop(0) if self.state.fpu else self.missing()

    def push(self, value):
        self.state.fpu.insert(0, value)

    # Numbers with all bits

    def with_bits(self, value):
        """The number with all bits that a value is, or is but for its sign. None if it has fewer."""
        while value.operation in (NEGATION, "fabs"):
            value = value.left
        kept = value.operation in SINES or value.returned is not None and value.returned[1] in self.returning
        return value if kept else None

    def sine(self, name, *operands, place):
        for operand in operands:
            self.note(operand, USED)
        value = Node(name, *operands, place=place)
        self.signatures[place, name] = value.signature()
        return value

    def note(self, value, use):
        for sine in value.ways:
            self.note(sine, use)
        if not (sine := self.with_bits(value)):
            return
        if value.operation == NEGATION:
            negated = value.place, NEGATED_SINE
            self.signatures[negated] = sine.signature()
            self.uses.setdefault(negated, set()).add(use)
        self.uses.setdefault(sine.returned or (sine.place, sine.operation), set()).add(use)

    def use(self, value):
        """A result of the function that is no number: a comparison or an integer."""
        self.note(value, USED)
        self.roots.append(value)

    # Instructions

    def read_block(self, instructions):
        for instruction, following in zip(instructions, [*instructions[1:], None]):
            if instruction.mnemonic.startswith("f"):
                self.read_floating(instruction)
            elif instruction.mnemonic == "ret":
                if len(self.state.fpu) == 1:
                    self.note(self.state.fpu[0], RETURNED)
                self.roots += self.state.fpu
                break
            elif instruction.mnemonic == "call":
                self.read_call(instruction, following)
            elif not instruction.mnemonic.startswith("j"):
                self.read_integer(instruction)

    def read_floating(self, instruction):
        name, address = instruction.mnemonic, instruction.address
        memory = next((o for o in instruction.operands if o.type == x86.X86_OP_MEM), None)
        numbers = [
            operand.reg - x86.X86_REG_ST0
            for operand in instruction.operands
            if operand.type == x86.X86_OP_REG and x86.X86_REG_ST0 <= operand.reg <= x86.X86_REG_ST7
        ]
        if name == "fld":
            self.push(self.load(memory) if memory else self.number(numbers[0]))
        elif name == "fild":
            self.push(self.load_integer(memory))
        elif name in CONSTANTS:
            self.push(leaf(CONSTANTS[name]))
        elif name in ("fst", "fstp", "fist", "fistp"):
            if name.startswith("fist"):
                self.use(self.number(0))
            else:
                self.read_store(memory, numbers)
            if name.endswith("p"):
                self.pop()
        elif name == "fxch":
            index = numbers[-1] if numbers else 1
            other = self.number(index)
            self.state.fpu[index], self.state.fpu[0] = self.state.fpu[0], other
        elif name == "fchs":
            self.state.fpu[:1] = [Node(NEGATION, self.number(0), place=address) if self.state.fpu else self.missing()]
        elif name in FUNCTIONS:
            self.state.fpu[:1] = [self.sine(FUNCTIONS[name], self.number(0), place=address)]
        elif name == "fptan":  # it leaves a 1.0 above the result
            self.state.fpu[:1] = [leaf("c1"), self.sine("tan", self.number(0), place=address)]
        elif name == "fsincos":
            angle = self.number(0)
            self.state.fpu[:1] = [self.sine("cos", angle, place=address), self.sine("sin", angle, place=address)]
        elif name == "fpatan":
            self.read_function("atan2", address)
        elif match := ARITHMETIC.match(name):
            self.read_arithmetic(match, memory, numbers, address)
        elif COMPARISON.match(name):
            self.use(self.number(0))
            if not memory and name != "ftst":
                self.use(self.number(numbers[0] if numbers else 1))
            for _ in range(len(name) - len(name.rstrip("p"))):
                self.pop()
        elif name == "fprem":
            dividend = self.pop()
            self.state.fpu[:1] = [Node("fmod", dividend, self.number(0))]
        elif name not in CONTROL:
            self.state.fpu.clear()

    def read_store(self, memory, numbers):
        value = self.number(0)
        if not memory:
            self.number(numbers[0])
            self.state.fpu[numbers[0]] = value
            return
        location = self.location(memory)
        if memory.size == 4 and self.with_bits(value):
            self.note(value, STORED)
            value = Node(ROUNDED, value)
        value.stores += location.base != STACK
        value.home = value.home or self.merged_value(location).text.replace("u@", "s@")
        if not location.varies:
            self.state.memory[location] = value
        self.roots.append(value)

    def read_function(self, name, address):
        """A function of st(1) and st(0), or of st(0) alone."""
        if name in TWO_ARGUMENTS:
            second = self.pop()
            self.state.fpu[:1] = [self.sine(name, self.number(0), second, place=address)]
        else:
            self.state.fpu[:1] = [self.sine(name, self.number(0), place=address)]

    def read_arithmetic(self, match, memory, numbers, address):
        integer, operation, reverse, pop = match.groups()
        target = 0
        if memory:
            left, right = self.number(0), self.load_integer(memory) if integer else self.load(memory)
        elif pop:
            target = numbers[0] if numbers else 1
            left, right = self.number(target), self.number(0)
        elif len(numbers) == 2:
            target = numbers[0]
            left, right = self.number(target), self.number(numbers[1])
        else:
            left, right = self.number(0), self.number(numbers[0])
        if reverse:
            left, right = right, left
        self.note(left, USED)
        self.note(right, USED)
        if operation == "add" and left is right:  # how MSVC computes x * 2
            result = Node("*", leaf("c2"), left, place=address)
        else:
            result = Node(OPERATIONS[operation], left, right, place=address)
        self.state.fpu[target] = result
        if pop:
            self.pop()

    def read_call(self, instruction, following):
        target = instruction.operands[0].imm if instruction.operands[0].type == x86.X86_OP_IMM else None
        name = self.executable.name(target)
        if "ftol" in name:  # a conversion to an integer
            self.use(self.number(0))
            self.pop()
        elif match := INTRINSIC.match(name):
            self.read_function(match[1], instruction.address)
        else:
            self.moments.append(next(Node.serials))
            self.pop_arguments(target, following)
            # The function may write to all memory but the variables that nobody else knows of.
            self.state.memory = {
                location: value
                for location, value in self.state.memory.items()
                if location.base == STACK and not self.state.escaped <= location.offset < 0
            }
            self.roots += self.state.fpu
            if RETURNS_FLOAT.search(name) or name in self.returning:
                result = leaf("call")
                result.returned = (instruction.address, name)
                self.signatures[result.returned] = "call"
                self.push(result)
        for register in ("eax", "ecx", "edx"):
            self.set_unknown(register, instruction)
        self.state.pushed = 0

    def pop_arguments(self, target, following):
        """Moves esp as the called function does."""
        count = self.executable.popped_arguments(target) if target else None
        if count is None:
            count = 0
            # A virtual function pops its arguments, unless the caller does so next.
            cleans_up = following and following.mnemonic == "add" and following.op_str.startswith("esp")
            if target is None and not cleans_up:
                count = self.state.pushed
        self.move_stack(count)

    def move_stack(self, count):
        self.state.registers["esp"] = Location(STACK, self.state.registers["esp"].offset + count)

    def set_unknown(self, register, instruction):
        self.state.registers[register] = Location(f"{register}.{instruction.address:x}", 0)

    def read_integer(self, instruction):
        """Follows integers as far as they are addresses, or copies of numbers."""
        name, operands = instruction.mnemonic, instruction.operands
        registers = self.state.registers
        target = REGISTERS.get(operands[0].reg) if operands and operands[0].type == x86.X86_OP_REG else None
        source = operands[1] if len(operands) > 1 else None
        if name == "push":
            self.move_stack(-4)
            self.state.memory.pop(registers["esp"], None)
            self.state.pushed += 4
        elif name == "pop":
            self.move_stack(4)
            if target:
                self.set_unknown(target, instruction)
        elif name in ("add", "sub") and target and source.type == x86.X86_OP_IMM:
            base, offset = registers[target]
            registers[target] = Location(base, offset + (source.imm if name == "add" else -source.imm))
        elif name in ("add", "sub") and target:
            self.set_unknown(target, instruction)
        elif name == "lea":
            location = self.location(source)
            if location.base == STACK:
                self.state.escaped = min(self.state.escaped, location.offset)
            if target and location.base and not location.varies:
                registers[target] = location
            elif target:
                self.set_unknown(target, instruction)
        elif name == "mov" and target:
            self.read_move(target, source, instruction)
        elif name == "mov" and operands[0].type == x86.X86_OP_MEM:
            self.read_integer_store(*operands)
        elif target and target != "esp" and name not in ("cmp", "test"):
            self.set_unknown(target, instruction)

    def read_move(self, target, source, instruction):
        registers = self.state.registers
        if source.type == x86.X86_OP_IMM:
            registers[target] = Location("", source.imm & 0xFFFFFFFF)
        elif source.type == x86.X86_OP_REG:
            if source.reg in REGISTERS:
                registers[target] = registers[REGISTERS[source.reg]]
            else:
                self.set_unknown(target, instruction)
        else:
            location = self.location(source)
            value = self.load(source) if source.size == 4 else None  # its address may be in the target
            if len(location.base) < LONGEST_BASE and not location.varies:
                registers[target] = Location(f"[{location.base}+{location.offset:x}]", 0)
            else:
                self.set_unknown(target, instruction)
            if value:
                self.state.copies[registers[target].base] = value

    def read_integer_store(self, target, source):
        location = self.location(target)
        if location.varies:
            return
        self.state.memory.pop(location, None)
        if source.type == x86.X86_OP_REG and source.reg in REGISTERS:
            value = self.state.copies.get(self.state.registers[REGISTERS[source.reg]].base)
            if value:
                self.state.memory[location] = value
        elif source.type == x86.X86_OP_IMM and target.size == 4:
            number = struct.unpack("<f", struct.pack("<I", source.imm & 0xFFFFFFFF))[0]
            self.state.memory[location] = leaf(constant(number))
