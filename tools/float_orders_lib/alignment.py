"""Compares signatures, and lines up what a function computes with what the original's does."""
import re
from collections import Counter
from functools import cache

# A signature's parts: names and offsets, and the operations.
TOKEN = re.compile(r"[\w:.*?$]+(?:\+[0-9a-f]+)?|[SP/]")
# A local variable or integer, which the two compilers put at different offsets.
LOCAL = re.compile(r"\b([siu])@([0-9a-f]+)")
# The source reader puts variables this far apart.
VARIABLE_SIZE = 0x10000
# The place of a local variable, or of a member of another object.
PLACE = re.compile(r"\b([siu]@|m\*?\+)([0-9a-f]+)")
OTHER_OBJECT = 0x100000000
# What an inline function does not have in the function that it is used in.
ARGUMENT = re.compile(r"a[0-9a-f]+(\+[0-9a-f]+)?")
# These say nothing about a value.
UNKNOWN = {"u", "s", "call", "m", "i"}

# How similar two signatures are if nothing is known of either one, and if nothing is known of one.
BOTH_UNKNOWN = 0.55
ONE_UNKNOWN = 0.3
# From the least to the most for those with something in common. Equal ones have 1.
LEAST_COMMON = 0.1
COMMON = 0.85

# The totals of an alignment are equal if they differ by less: the rest is rounding.
ROUNDING = 1e-9


def known_tokens(signature):
    """How often each part of a signature is there that both sides should have."""
    tokens = Counter(TOKEN.findall(LOCAL.sub(r"\1", signature)))
    return {token: count for token, count in tokens.items() if token not in UNKNOWN and not ARGUMENT.fullmatch(token)}


@cache
def similarity(source, original):
    # The compilers need not agree on what is the index of an array and what a constant offset.
    source, original = source.replace("*", ""), original.replace("*", "")
    if source == original:
        return 1.0
    left, right = known_tokens(source), known_tokens(original)
    if not left and not right:
        return BOTH_UNKNOWN
    common = sum(min(count, right.get(token, 0)) for token, count in left.items())
    if common:
        return LEAST_COMMON + COMMON * 2 * common / (sum(left.values()) + sum(right.values()))
    return 0 if left and right else ONE_UNKNOWN


def unmistakable(source, original):
    """{source: original} for the calls that are in both lists only once, and say more than their function."""
    return {
        row: original.index(signature)
        for row, signature in enumerate(source)
        if source.count(signature) == original.count(signature) == 1 and len(known_tokens(signature)) > 1
    }


def places(signature):
    """Where the parts of a value are in memory. The members of other objects are like those of one variable."""
    found = ((match[1][-1] == "@", int(match[2], 16)) for match in PLACE.finditer(signature))
    # A member's offset is negative if the pointer is to a later part of the object.
    return tuple(place if local else OTHER_OBJECT + (place ^ 1 << 31) - (1 << 31) for local, place in found)


def align(scores, rows, columns, least, cost):
    """The pairs of rows and columns with the highest total, if both stay in order: the total and {row: column}.

    `scores` has a list for each row. A pair needs more than `least`, and `cost` is subtracted for each, so that
    one good pair is better than two bad ones.
    """

    def gain(i, j):
        """The total from this pair on, or None if it is not a possible one."""
        score = scores[rows[i]][columns[j]]
        return totals[i + 1][j + 1] + score - cost if score > least else None

    totals = [[0] * (len(columns) + 1) for _ in range(len(rows) + 1)]
    for i in reversed(range(len(rows))):
        for j in reversed(range(len(columns))):
            totals[i][j] = max(totals[i + 1][j], totals[i][j + 1], gain(i, j) or 0)
    pairs = {}
    i = j = 0
    while i < len(rows) and j < len(columns):
        total = gain(i, j)
        if total is not None and abs(totals[i][j] - total) < ROUNDING:
            pairs[rows[i]] = columns[j]
            i += 1
            j += 1
        elif totals[i][j] == totals[i + 1][j]:
            i += 1
        else:
            j += 1
    return totals[0][0], pairs


def nearest_twin(index, alike):
    """Of the numbers of equal expressions the one next to `index`, or None.

    If several branches end alike, MSVC keeps one copy of the end for all of them. So the others have no
    partner, but what is known of the copy is true for them too.
    """
    return min(alike, key=lambda other: (abs(other - index), other), default=None)
