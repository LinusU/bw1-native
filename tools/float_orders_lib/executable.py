"""The original executable: its functions, their instructions and the constants."""
import bisect
import re
import struct
from functools import cache
from typing import NamedTuple

import capstone
import pefile
from capstone.x86 import X86_OP_IMM

from .expressions import constant
from .names import original_object

# The functions. The pieces that clean up after an exception, which follow them, compute nothing.
CODE = range(0x401000, 0x8A7000)
# Where the constants are. A number from here is known, unlike one from a variable.
CONSTANT_ADDRESSES = range(0x8A9000, 0x9C0000)
SYMBOL = re.compile(r"(\S+) = (\S+?):0x([0-9A-Fa-f]+);")
SIZE = re.compile(r"size:0x([0-9A-F]+)")


class Symbol(NamedTuple):
    address: int
    name: str
    size: int


class Executable:
    def __init__(self, path, symbols):
        self.functions = {}
        self.objects = []
        self.read_symbols(symbols)
        file = pefile.PE(path, fast_load=True)
        self.base = file.OPTIONAL_HEADER.ImageBase
        self.image = file.get_memory_mapped_image()
        self.decoder = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        self.decoder.detail = True

    def read_symbols(self, path):
        for line in path.read_text().splitlines():
            if match := SYMBOL.match(line):
                size = SIZE.search(line)
                symbol = Symbol(int(match[3], 16), match[1], int(size[1], 16) if size else 0)
                if "type:function" in line:
                    self.functions[symbol.address] = symbol
                else:
                    self.objects.append(symbol)
        self.objects.sort()

    def game_functions(self):
        """The addresses of the functions to read, in the order of the symbols."""
        return [symbol.address for symbol in self.functions.values() if symbol.size and symbol.address in CODE]

    def name(self, address):
        symbol = self.functions.get(address)
        return symbol.name if symbol else ""

    def bytes(self, address, size):
        return bytes(self.image[address - self.base : address - self.base + size])

    def instructions(self, address):
        """The instructions of a function by address, as far as the first bytes that are none."""
        code = self.bytes(address, self.functions[address].size)
        return {instruction.address: instruction for instruction in self.decoder.disasm(code, address)}

    def direct_calls(self, address):
        """The calls in a function: the address of each and that of the function called. Skips tables in the code."""
        end = address + self.functions[address].size
        code = self.bytes(address, end - address)
        calls = []
        position = address
        while position < end:
            for instruction in self.decoder.disasm(code[position - address :], position):
                position = instruction.address + instruction.size
                if instruction.mnemonic == "call" and instruction.operands[0].type == X86_OP_IMM:
                    calls.append((instruction.address, instruction.operands[0].imm))
            position += 1
        return calls

    @cache
    def popped_arguments(self, address):
        """How many bytes of arguments a function takes off the stack, or None if that is not known."""
        if address not in self.functions:
            return None
        returns = [i for i in self.instructions(address).values() if i.mnemonic == "ret"]
        if not returns:
            return None
        return returns[-1].operands[0].imm if returns[-1].operands else 0

    def constant(self, address, size):
        """The signature of the number at an address: a float, or a double."""
        if size == 4:
            return constant(struct.unpack("<f", self.bytes(address, 4))[0])
        return constant(struct.unpack("<d", self.bytes(address, 8))[0])

    def global_value(self, address):
        """The signature of a global variable."""
        index = bisect.bisect_right(self.objects, address, key=lambda symbol: symbol.address) - 1
        symbol = self.objects[index]
        if index < 0 or address - symbol.address > symbol.size:
            return f"g?{address:x}"
        if symbol.name.startswith("__real@"):
            return self.constant(address, 4)
        return f"g:{original_object(symbol.name)}+{address - symbol.address:x}"

    def indexed_global(self, address):
        """The signature of an element of a global array, if an offset from a register is the array's address."""
        value = self.global_value(address) if self.objects and address >= self.objects[0].address else ""
        return value + "*" if value.startswith("g:") else None


def split_blocks(instructions, entry):
    """The instructions of each block by its address, and the blocks that can follow each."""

    def target(jump):
        operand = jump.operands[0]
        return [operand.imm] if operand.type == X86_OP_IMM and operand.imm in instructions else []

    starts = {entry}
    for instruction in instructions.values():
        if instruction.mnemonic.startswith("j"):
            starts.update(target(instruction))
        if instruction.mnemonic.startswith("j") or instruction.mnemonic == "ret":
            starts.add(instruction.address + instruction.size)
    blocks, successors = {}, {}
    block = None
    for address, instruction in instructions.items():
        if block is None:
            block = address
            blocks[block] = []
        blocks[block].append(instruction)
        after = address + instruction.size
        following = [after] if after in instructions else []
        if instruction.mnemonic.startswith("j"):
            always = instruction.mnemonic == "jmp"
            successors[block] = target(instruction) if always else following + target(instruction)
        elif instruction.mnemonic == "ret":
            successors[block] = []
        elif after in starts or not following:
            successors[block] = following
        else:
            continue
        block = None
    return blocks, successors


def block_order(blocks, successors, entry):
    """The blocks in an order that has those before a block first, except in loops."""
    finished = []
    seen = {entry}
    path = [(entry, iter(successors[entry]))]
    while path:
        block, following = path[-1]
        successor = next((other for other in following if other not in seen), None)
        if successor is None:
            finished.append(block)
            path.pop()
        else:
            seen.add(successor)
            path.append((successor, iter(successors[successor])))
    order = finished[::-1]
    # Only a switch's table leads to the others.
    for block in sorted(blocks):
        if block not in seen and any(i.mnemonic.startswith("f") for i in blocks[block]):
            order.append(block)
    return order
