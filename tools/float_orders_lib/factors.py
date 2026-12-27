"""Merges the constant factors of a product where the original's compiler did.

MSVC made one multiplication of x * 0.5f / 3.0f in many places, and left it at two in others. That matters where
the factors together are no float, or where x has more bits than one. Each function of the original shows which
numbers it has.
"""
import math
import re
import struct
from typing import NamedTuple

VALUE = r"%[\w.$\"-]+"
NUMBER = r"0x[0-9A-F]{16}|-?\d+\.\d+e[+-]\d+"
OPERATION = re.compile(rf"^  ({VALUE}) = f(mul|div) (?:\w+ )*?(float|double) ({VALUE}|{NUMBER}), ({VALUE}|{NUMBER})(.*)$")


class Step(NamedTuple):
    """A multiplication by a constant, or a division by one."""

    line: int
    result: str
    kind: str
    operand: str
    factor: float
    debug: str


def literal_value(text):
    """The number of a literal in the IR, which has floats as doubles too."""
    return struct.unpack(">d", bytes.fromhex(text[2:]))[0] if text.startswith("0x") else float(text)


def literal(value):
    return "0x" + struct.pack(">d", value).hex().upper()


def as_float(value):
    return struct.unpack("<f", struct.pack("<f", value))[0]


def read_step(number, line):
    match = OPERATION.match(line)
    if not match:
        return None
    result, operation, kind, left, right, debug = match.groups()
    if operation == "mul" and right.startswith("%"):
        left, right = right, left
    if right.startswith("%") or not left.startswith("%"):
        return None
    factor = literal_value(right)
    if operation == "div":
        factor = 1 / factor if factor else 0.0
    return Step(number, result, kind, left, factor, debug) if factor and math.isfinite(factor) else None


def constant_products(lines):
    """The multiplications by constants that follow one another, each with a result that only the next one uses."""
    steps, uses = {}, {}
    for number, line in enumerate(lines):
        for value in re.findall(VALUE, line.split(" = ", 1)[-1]):
            uses[value] = uses.get(value, 0) + 1
        if step := read_step(number, line):
            steps[step.result] = step

    def before(step):
        previous = steps.get(step.operand)
        return previous if previous and previous.kind == step.kind and uses[step.operand] == 1 else None

    followed = {previous.result for step in steps.values() if (previous := before(step))}
    for step in steps.values():
        if step.result not in followed:
            product = [step]
            while previous := before(product[0]):
                product.insert(0, previous)
            if len(product) > 1:
                yield product


def merge_factors(lines, merged):
    """The lines with fewer multiplications.

    merged(debug, factors) returns the one factor that the original has for several, or None if it has not. The
    first argument is the end of the line with the last of them.
    """
    changed = {}
    for product in constant_products(lines):
        parts = [(first, last) for last in range(len(product), 1, -1) for first in range(last - 1)]
        for first, last in sorted(parts, key=lambda part: part[0] - part[1]):
            end = product[last - 1]
            factor = merged(end.debug, [step.factor for step in product[first:last]])
            if factor is not None:
                changed |= {step.line: [] for step in product[first:last]}
                changed[end.line] = multiplication(end, product[first].operand, factor)
                break
    return [text for number, line in enumerate(lines) for text in changed.get(number, [line])]


def multiplication(step, operand, factor):
    """The operation of a step with another operand and factor, done with doubles if the factor is no float."""
    if step.kind == "double" or factor == as_float(factor):
        return [f"  {step.result} = fmul {step.kind} {operand}, {literal(factor)}{step.debug}"]
    base = step.result.replace('"', "")[1:]
    return [
        f'  %"{base}.operand" = fpext float {operand} to double{step.debug}',
        f'  %"{base}.exact" = fmul double %"{base}.operand", {literal(factor)}{step.debug}',
        f'  {step.result} = fptrunc double %"{base}.exact" to float{step.debug}',
    ]
