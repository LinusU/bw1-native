"""Floating point expressions, the common form of the sources and the original's machine code.

Both are read into nodes: operations, functions such as a sine, and leaves for the values that come from
elsewhere. The two sides are compared by text, the signature of a node. It says what a value is made of but
not in which order, because the order is what differs:

  c0.5              a constant, without its sign
  a4                the stack argument at offset 4
  g:g_camera+8      the global object g_camera at offset 8
  m+1c              a member at offset 0x1c of some object
  s@10, u@10        a local variable at offset 0x10, and one with different values on different ways here
  i, call, u        an integer, what a function returned, and a value that is not known
  S(+x -y), P(x y)  a sum and a product of three operands or more, or of two
  (x/y), sin(x)     a division and a function
"""
import bisect
import itertools
import math
import zlib
from typing import NamedTuple

NEGATION = "negation"
NEGATED_SINE = "negated"  # the name for the negation of a sine or the like, which may keep all its bits too
ROUNDED = "rounded"  # a value that was stored as a float; the same expression as its operand
LEAF = "leaf"
# The functions whose results have all the bits that the FPU has, whatever its precision is set to.
SINES = {"sin", "cos", "tan", "atan2", "atan", "acos", "asin", "pow", "exp", "log", "log10"}
# A signature names all it is made of, and doubles with each use of a value. Longer ones become a checksum.
LONGEST_SIGNATURE = 500


class Operand(str):
    """An operand's signature. The brief one says where a sum is in memory, and not what it is made of.

    Neither tells x - y from y - x, but `sign` does: it is 1 for the one and -1 for the other. `moment` tells
    which operand was there first, or is None: see chains().
    """

    def __new__(cls, signature, brief, sign=1, moment=None):
        operand = super().__new__(cls, signature)
        operand.brief = brief
        operand.sign = sign
        operand.moment = moment
        return operand

    @classmethod
    def of(cls, node, moments=()):
        stored = node.home and node.operation in ("+", "-")
        brief = node.home if stored else node.brief()
        moment = None if node.latest == math.inf else bisect.bisect(moments, node.latest)
        return cls(node.signature(), brief, node.signed()[0], moment)

    def __getnewargs__(self):
        return str(self), self.brief, self.sign, self.moment


class Node:
    """A value: `operation` is one of + - * /, one of the names above, or the name of a function."""

    __slots__ = (
        "operation", "left", "right", "place", "serial", "latest", "stores", "home", "uses", "returned", "ways",
        "text", "short", "both",
    )
    serials = itertools.count()

    def __init__(self, operation, left=None, right=None, place=None):
        self.operation = operation
        self.left = left
        self.right = right
        self.place = place  # where it is computed: a source location, or the address of the instruction
        self.serial = next(Node.serials)  # operands have a lower number than what is made of them
        # The number of the last value from elsewhere that it is made of, or infinity if that is not known.
        self.latest = max((node.latest for node in (left, right) if node), default=self.serial)
        self.stores = 0  # how many stores there are for others to see
        self.home = None  # the signature of the first place in memory that it was stored to
        self.uses = 0
        self.returned = None  # for the result of a call: its address and the function's name
        self.ways = ()  # for a register that depends on the way to a block: the sines it may have
        self.text = None
        self.short = None
        self.both = None

    def signature(self):
        if self.operation == ROUNDED:
            return self.left.signature()
        if self.text is None:
            self.text = shortened(self.describe(Node.signature))
        return self.text

    def brief(self):
        """The signature, with a local variable for each sum within it, or the place where it was stored."""
        if self.operation == ROUNDED:
            return self.left.brief()
        if self.short is None:
            self.short = self.text if self.operation == LEAF else self.describe(Node.within)
        return self.short

    def within(self):
        """The brief signature as a part of another one."""
        return self.home or "s" if self.operation in ("+", "-") else self.brief()

    def signed(self):
        """The sign, and a signature that has the signs of all within: 1 for x - y, and -1 for y - x."""
        if self.both is None:
            self.both = self.find_sign()
        return self.both

    def find_sign(self):
        if self.operation == LEAF:
            return 1, self.text
        if self.operation in ("+", "-"):
            operands, _ = sum_operands(self)
            terms = [(text, sign * own) for sign, node in operands for own, text in [node.signed()] if text != "c0"]
            terms = sorted(terms) or [("c0", 1)]
            first = terms[0][1]
            return first, shortened("S(" + " ".join(f"{'+' if sign == first else '-'}{text}" for text, sign in terms) + ")")
        nodes = product_operands(self)[0] if self.operation == "*" else [node for node in (self.left, self.right) if node]
        signs, texts = zip(*(node.signed() for node in nodes)) if nodes else ((), ())
        if self.operation == ROUNDED:
            return signs[0], texts[0]
        if self.operation == NEGATION:
            return -signs[0], texts[0]
        if self.operation in ("*", "/"):
            sign, texts = math.prod(signs), sorted(texts) if self.operation == "*" else texts
        else:
            sign, texts = 1, [f"{'+' if own > 0 else '-'}{text}" for own, text in zip(signs, texts)]
        return sign, shortened(f"{self.operation}({' '.join(texts)})")

    def describe(self, signature):
        """The signature, from those that the function gives for the operands."""
        if self.operation in ("+", "-"):
            return self.describe_sum(signature)
        if self.operation == "*":
            return self.describe_product(signature)
        if self.operation == "/":
            return f"({signature(self.left)}/{signature(self.right)})"
        if self.operation == NEGATION:
            return signature(self.left)
        operands = [signature(node) for node in (self.left, self.right) if node]
        return f"{self.operation}({','.join(operands)})"

    def describe_sum(self, signature):
        operands, _ = sum_operands(self)
        terms = sorted((text, sign) for sign, node in operands if (text := signature(node)) != "c0")
        terms = terms or [("c0", 1)]
        # The first is positive: the compilers negate a sum as they like, for example to subtract it.
        first = terms[0][1]
        return "S(" + " ".join(("+" if sign == first else "-") + text for text, sign in terms) + ")"

    def describe_product(self, signature):
        factors = sorted(signature(node) for node in product_operands(self)[0])
        factors = [text for text in factors if text != "c1"] or ["c1"]
        if "c0" in factors:
            return "c0"
        return factors[0] if len(factors) == 1 else "P(" + " ".join(factors) + ")"


def shortened(text):
    return text if len(text) <= LONGEST_SIGNATURE else f"D{zlib.crc32(text.encode()) & 0xFFFF:x}"


def leaf(signature):
    node = Node(LEAF)
    node.text = signature
    if signature[0] in "ac" and signature != "call":
        node.latest = 0  # arguments and constants are there from the beginning
    elif signature.startswith("s@"):
        node.latest = math.inf  # nobody knows when it was stored
    return node


def constant(value):
    """The signature of a number. The sign is left out, because a compiler may turn x + -2 into x - 2."""
    return f"c{abs(value):.6g}"


# The association of a sum or product is a tree: the number of an operand, or a pair of trees. While a chain is
# collected a pair has the node that computes it as well.


def shifted(tree, count):
    """The tree with its operands numbered from `count`."""
    if isinstance(tree, int):
        return tree + count
    return shifted(tree[0], count), shifted(tree[1], count), tree[2]


def joined(left, right, node):
    """The operands and tree of an operation, from those of its two sides."""
    return left[0] + right[0], (left[1], shifted(right[1], len(left[0])), node)


def sum_operands(node, sign=1, root=True):
    """The operands of a sum as (sign, node), and its tree. A value that is used twice is computed by itself."""
    if node.operation in ("+", "-") and (root or node.uses <= 1):
        left = sum_operands(node.left, sign, False)
        right = sum_operands(node.right, sign if node.operation == "+" else -sign, False)
        return joined(left, right, node)
    if node.operation == NEGATION and node.uses <= 1:
        return sum_operands(node.left, -sign, False)
    return [(sign, node)], 0


def product_operands(node, root=True):
    """The operands of a product and its tree. Signs do not matter: they never change how it is rounded."""
    if node.operation == "*" and (root or node.uses <= 1):
        return joined(product_operands(node.left, False), product_operands(node.right, False), node)
    if node.operation == NEGATION and node.uses <= 1:
        return product_operands(node.left, False)
    return [node], 0


class Chain(NamedTuple):
    """A sum or product of three operands or more, whose result depends on the order."""

    kind: str  # S or P, as in signatures
    operands: list  # as Operand
    signs: list  # 1 or -1 for each
    tree: tuple
    node: Node


def reachable(roots):
    nodes = {}
    waiting = list(roots)
    while waiting:
        node = waiting.pop()
        if id(node) not in nodes:
            nodes[id(node)] = node
            waiting += [operand for operand in (node.left, node.right) if operand]
    return list(nodes.values())


def chains(roots, moments=()):
    """Every chain that these nodes are made of, the last one first. Counts the uses of all of them.

    `moments` has the serial numbers at each call and at the start of each block. The compilers do not move a
    value from elsewhere past those, so of two operands the same one comes first on both sides.
    """
    nodes = reachable(roots)
    for node in nodes:
        node.uses = node.stores
    for node in nodes:
        for operand in (node.left, node.right):
            if operand:
                operand.uses += 1
    for node in nodes:
        if node.operation != LEAF:
            node.text = node.short = node.both = None  # it may be split up differently now
    found = []
    inside = set()

    def mark(tree):
        if not isinstance(tree, int):
            inside.add(id(tree[2]))
            mark(tree[0])
            mark(tree[1])

    for node in sorted(nodes, key=lambda node: -node.serial):  # the whole of an expression before its parts
        if id(node) in inside or node.operation not in ("+", "-", "*"):
            continue
        if node.operation == "*":
            operands, tree = product_operands(node)
            chain = Chain("P", [Operand.of(n, moments) for n in operands], [1] * len(operands), tree, node)
        else:
            operands, tree = sum_operands(node)
            chain = Chain("S", [Operand.of(n, moments) for _, n in operands], [sign for sign, _ in operands], tree, node)
        mark(tree)
        if len(operands) > 2:
            found.append(chain)
    return found


def normalized(tree):
    """The tree with the sides of each operation sorted, to compare it with another one."""
    if isinstance(tree, int):
        return tree
    left, right = sorted((normalized(tree[0]), normalized(tree[1])), key=str)
    return left, right


def renumbered(tree, numbers):
    """The tree with other numbers for its operands, from a mapping or list."""
    if isinstance(tree, int):
        return numbers[tree]
    return renumbered(tree[0], numbers), renumbered(tree[1], numbers)


def plain(tree):
    """The tree without its nodes."""
    return tree if isinstance(tree, int) else (plain(tree[0]), plain(tree[1]))


def tree_nodes(tree):
    return [] if isinstance(tree, int) else [tree[2], *tree_nodes(tree[0]), *tree_nodes(tree[1])]
