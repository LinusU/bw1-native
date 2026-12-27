"""The parts of an expression that tools/x87_single.py may see by themselves.

The source reader follows a value through the variable that it was assigned to, as MSVC did, so an expression here
may be made of several statements. The launcher works before LLVM removes the variables, and has an expression for
each. The order of such a part is known if the original did not mix its operands with those of the rest. If it did,
the launcher needs the whole of it: see Orders.whole_order there."""
from itertools import product
from typing import NamedTuple

LARGEST = 64  # with more ways to split up an operation than this, only the first and last are used


class Operation(NamedTuple):
    left: object  # the number of an operand, or an operation
    right: object
    place: tuple

    def lines(self):
        """The place without its columns: another one means that this may be another statement."""
        return tuple(step[:2] for step in self.place or ())


def operand_numbers(tree):
    return frozenset([tree]) if isinstance(tree, int) else operand_numbers(tree[0]) | operand_numbers(tree[1])


def splits(operation):
    """The operands and places of this operation, for every choice of what below it has a variable."""
    sides = []
    for side in operation[:2]:
        choices = []
        if not isinstance(side, int):
            choices += splits(side)
        if isinstance(side, int) or side.lines() != operation.lines():
            choices.append(([operand_numbers(side)], []))
        sides.append(choices)
    if len(sides[0]) * len(sides[1]) > LARGEST:
        sides = [[choices[0], choices[-1]] for choices in sides]
    return [(left[0] + right[0], [operation.place, *left[1], *right[1]]) for left, right in product(*sides)]


def starts(operation, above=None):
    """The operations that a part may end with: the last one, and those that may be assigned to a variable."""
    if isinstance(operation, int):
        return []
    here = [operation] if above is None or operation.lines() != above.lines() else []
    return here + starts(operation.left, operation) + starts(operation.right, operation)


def within(order, operands):
    """The order of the operands of a part, each a set of the whole's operands. None if the original mixed them."""
    numbers = {operand: number for number, operand in enumerate(operands)}
    whole = frozenset().union(*operands)

    def renumbered(tree):
        here = operand_numbers(tree)
        if here in numbers:
            return numbers[here]
        if isinstance(tree, int):
            return None
        sides = renumbered(tree[0]), renumbered(tree[1])
        return None if None in sides else sides

    while operand_numbers(order) != whole:
        if isinstance(order, int):
            return None
        order = next((side for side in order if operand_numbers(side) >= whole), 0)
    return renumbered(order)


def parts(sites, order):
    """The places and order of each part. `sites` is the tree of the sources, with the place of each operation."""
    if sites is None:
        return
    count = len(operand_numbers(sites))
    for operation in starts(sites):
        for operands, places in splits(operation):
            if 2 < len(operands) and (len(operands) < count or operation is not sites):
                part = within(order, operands)
                if part is not None:
                    yield frozenset(places), part
