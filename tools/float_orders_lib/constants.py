"""Finds the constants that have another value in the original than clang gives them.

MSVC computes an expression of constants, such as 135.0f * PI_F / 180.0f, with doubles and keeps the result as
one where it is used directly. Clang rounds every step to a float. In other places MSVC makes a float of a literal
that is a double in the sources. Each function of the original shows which value it has.
"""
import math
import re
import struct
from collections import defaultdict
from functools import partial
from multiprocessing import Pool

from capstone.x86 import X86_OP_IMM, X86_OP_MEM

from .executable import CONSTANT_ADDRESSES, Executable
from .factors import as_float, literal_value
from .names import original_name
from .places import STANDARD_LIBRARY, place_key

LITERAL = re.compile(r"(?<![\w.%@])(0x[0-9A-F]{16}|-?\d+\.\d+e[+-]\d+)(?![\w.])")
LOCATION = re.compile(r"!dbg !(\d+)")
DIVISOR = re.compile(r"= fdiv (?:\w+ )*\S+, ([^\s,]+)")
# How far the roundings of a few steps can take a number, for one part of it.
ROUNDING = 1e-6
CHUNK = 50  # functions for a process at a time

# The executable, which each process opens for itself.
opened = None


def open_executable(path, symbols):
    global opened
    opened = Executable(path, symbols)


def source_constants(unit, body):
    """The constants of a function in the IR, each with its place and whether something is divided by it."""
    found = set()
    for line in body.split("\n"):
        location = LOCATION.search(line)
        if not location:
            continue
        divisor = DIVISOR.search(line)
        place = unit.place(location[1])[:1]
        if place and STANDARD_LIBRARY not in place[0][0]:
            found |= {
                (place, literal_value(match[0]), bool(divisor) and match.start() == divisor.start(1))
                for match in LITERAL.finditer(line)
            }
    return found


def function_constants(address):
    """The numbers that the floating point of an original function refers to, and those it has as integers."""
    found = set()
    for instruction in opened.instructions(address).values():
        operand = instruction.operands[-1] if instruction.operands else None
        if operand is None:
            continue
        if operand.type == X86_OP_IMM and instruction.mnemonic in ("mov", "push"):
            found.add(struct.unpack("<f", struct.pack("<I", operand.imm & 0xFFFFFFFF))[0])
        elif operand.type == X86_OP_MEM and re.match(r"f(?!i)", instruction.mnemonic) and operand.size in (4, 8):
            place = operand.mem
            if not place.base and not place.index and place.disp in CONSTANT_ADDRESSES:
                kind = "<f" if operand.size == 4 else "<d"
                found.add(struct.unpack(kind, opened.bytes(place.disp, operand.size))[0])
    return found


def original_constants(path, symbols, jobs):
    """The constants of all functions of the original, by the name that both sides have."""
    executable = Executable(path, symbols)
    addresses = executable.game_functions()
    constants = defaultdict(set)
    with Pool(jobs, partial(open_executable, path, symbols)) as pool:
        for address, found in zip(addresses, pool.map(function_constants, addresses, CHUNK)):
            constants[original_name(executable.name(address))] |= {abs(value) for value in found}
    return constants


def original_value(value, constants):
    """What a function of the original has for a constant of the sources, or None if it has neither."""
    if abs(value) in constants:
        return value
    near = [other for other in constants if abs(other - abs(value)) <= ROUNDING * abs(value)]
    if not near or not value:
        return None
    closest = min(near, key=lambda other: abs(other - abs(value)))
    return closest if value > 0 else -closest


def original_divisor(value, constants):
    """The same for a divisor. The original has its reciprocal, which tools/x87_single.py makes from it."""
    if not value or not constants.isdisjoint({abs(value), abs(1 / value), as_float(abs(1 / value))}):
        return value
    factor = original_value(1 / value, constants)
    return 1 / factor if factor else None


def place_constants(units, originals):
    """The constants with another value in the original: {place: {value in the sources: value there}}."""
    found = defaultdict(set)
    for functions in units:
        for name, constants in functions:
            for place, value, divides in constants:
                there = original_divisor if divides else original_value
                if name in originals and (other := there(value, originals[name])) is not None:
                    found[place, value].add(other)
    table = defaultdict(dict)
    for (place, value), others in sorted(found.items()):
        # An inline function's place is in several functions. They have to agree.
        if len(others) == 1 and value not in others:
            table[place_key([place])][repr(value)] = others.pop()
    return dict(table)


def original_factor(factors, constants):
    """What a function of the original has for these factors of a product together, or None if it has each."""
    if all(abs(factor) in constants or as_float(abs(factor)) in constants for factor in factors):
        return None
    return original_value(math.prod(factors), constants)


def place_factors(units):
    """The factors that stand for several in the original: {place: [factor, ...]}.

    Of each unit this takes what its functions have, as tuples of place, product of the factors in the sources and
    the original's factor or None.
    """
    found = defaultdict(set)
    for factors in units:
        for place, product, factor in factors:
            found[place, product].add(factor)
    table = defaultdict(list)
    for (place, _), others in sorted(found.items()):
        if len(others) == 1 and None not in others:
            table[place_key([place])] += others
    return dict(table)
