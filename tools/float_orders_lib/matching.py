"""Finds the original's order for every sum and product of the sources.

A function of the sources is lined up with the one of the same name in the original. The names of values,
their offsets and constants tell which chain is which, and then which operand. The original's order of the
operands is the result.
"""
import itertools
import re
from collections import Counter, defaultdict
from typing import NamedTuple

from .alignment import VARIABLE_SIZE, align, nearest_twin, places, similarity
from .expressions import Operand, normalized, renumbered
from .names import source_name
from .original import OriginalCall
from .parts import Operation
from .places import inlined_copies, own_key

# What is known about a chain.
SAME = "same"  # the original's order is that of the sources
DIFFERS = "differs"
SIMPLE = "simple"  # without zeros and ones it has only one or two operands, so there is only one order
AMBIGUOUS = "ambiguous"  # operands with different places in the order cannot be told apart
CALLED = "called"  # it is in an inline function that the original calls here
NO_CHAIN = "no chain"  # the original has nothing like it
NO_FUNCTION = "no function"

# What the compilers leave out of a sum or product.
NEUTRAL = {"S": "c0", "P": "c1"}

# Chains with less than this in common are not the same. It is also what a pair costs in the alignment.
LEAST_SCORE = 0.4
# For chains that are not in order. MSVC moves blocks, so some are elsewhere, but a mistake is easier there.
LEAST_SCORE_MOVED = 0.7
# A call instead of the function's own chain: a little better than the same chain without a call.
CALL_SCORE = 1.02
# For a chain that has the order of the sources already.
SAME_ORDER_BONUS = 0.04
# For each operand with the wrong sign.
SIGN_PENALTY = 0.08
# All pairings of so many operands are tried. With more, each operand gets the best one that is left.
MOST_PERMUTED = 7
# Pairings that are worse than the best by less than this are as good.
TIE = 0.03
# Compared with 1, for a value of which only one side knows what it is the sum of. The other knows its place.
SUM_IN_MEMORY = 0.95
# Members at different offsets have nothing in common, but are still more alike than a member and an argument: MSVC
# may address an object from its middle. This much counts in favour of such a pair, but does not make it similar.
OF_A_KIND = 0.12
MEMBER = re.compile(r"(m\*?)\+([0-9a-f]+)")
# What similarity above LEAST_SCORE is worth if it is only there with all members moved by the same distance: see
# find_moves. Two chains like that should not be preferred to one that is the same.
MOVED = 0.45


class Placement(NamedTuple):
    """What was found for a chain of the sources."""

    function: str
    places: frozenset
    status: str
    order: tuple = None
    sites: Operation = None  # of the sources: see SourceChain


class Operands(NamedTuple):
    """The part of a chain that is compared with the original's."""

    kind: str
    operands: list
    signs: list
    order: tuple


class Fit(NamedTuple):
    """How well a chain fits one of the original's."""

    score: float
    pairings: list | tuple = ()  # equally good ones: for each operand the number of the original's


UNFIT = Fit(-1)


class Expression:
    """A chain of the sources, and what the original may have instead of it."""

    def __init__(self, chain, callable_names):
        self.chain = chain
        self.callable_names = callable_names  # by inlined copy that it is in: the functions the original may call there
        neutral = NEUTRAL[chain.kind]
        self.kept = [i for i, operand in enumerate(chain.operands) if operand != neutral]
        self.dropped = [i for i, operand in enumerate(chain.operands) if operand == neutral]
        operands = [chain.operands[i] for i in self.kept]
        signs = [chain.signs[i] for i in self.kept]
        self.reduced = Operands(chain.kind, operands, signs, self.without_neutral(chain.order))
        self.with_zeros = None
        if chain.kind == "S" and self.dropped:
            # Zeros that the original's compiler did not know of are read from memory there.
            operands = ["s" if operand == "c0" else operand for operand in chain.operands]
            self.with_zeros = Operands(chain.kind, operands, chain.signs, chain.order)

    def without_neutral(self, tree):
        if isinstance(tree, int):
            return self.kept.index(tree) if tree in self.kept else None
        left, right = self.without_neutral(tree[0]), self.without_neutral(tree[1])
        if left is None or right is None:
            return left if right is None else right
        return left, right

    def with_neutral(self, tree):
        """The order of all operands, from one without zeros or ones. Those come last."""
        tree = renumbered(tree, self.kept)
        for number in self.dropped:
            tree = tree, number
        return normalized(tree)

    def fit(self, original, inlined=frozenset()):
        """How well it fits one of the original's, if the original has these copies inline too."""
        if isinstance(original, OriginalCall):
            callable_names = (names for copy, names in self.callable_names.items() if copy not in inlined)
            return Fit(CALL_SCORE) if any(original.function in names for names in callable_names) else UNFIT
        compared = self.reduced
        fit = fit_operands(compared, original)
        if fit.score < 0 and self.with_zeros and len(self.with_zeros.operands) == len(original.operands):
            compared = self.with_zeros
            fit = fit_operands(compared, original)
        if fit.score > LEAST_SCORE and normalized(compared.order) in original_orders(original, fit.pairings):
            return Fit(fit.score + SAME_ORDER_BONUS, fit.pairings)
        return fit

    def orders(self, original, pairings):
        """The original's order of these operands, for each of the pairings."""
        orders = original_orders(original, pairings)
        if len(pairings[0]) == len(self.kept):
            return {self.with_neutral(order) for order in orders}
        return orders


def original_orders(original, pairings):
    """The original's order with the operands' numbers in the sources, for each of the pairings."""
    orders = set()
    for pairing in pairings:
        numbers = {there: here for here, there in enumerate(pairing)}
        orders.add(normalized(renumbered(original.order, numbers)))
    return orders


def fit_operands(source, original):
    if source.kind != original.kind or not 3 <= len(source.operands) == len(original.operands):
        return UNFIT
    score, pairings = pair_operands(source.operands, original.operands, (source.signs, original.signs))
    return Fit(score - SIGN_PENALTY * wrong_signs(source.signs, original.signs, pairings[0]), pairings)


def wrong_signs(source, original, pairing):
    """How many operands have another sign than their partners. A sum may be computed negated as a whole."""
    signs = [sign * original[there] for sign, there in zip(source, pairing)]
    return min(signs.count(1), signs.count(-1))


class Likeness(NamedTuple):
    """How similar two operands are, and the places in memory in the forms that are the most alike.

    of_a_kind is OF_A_KIND for two members without anything else in common.
    """

    score: float
    here: tuple
    there: tuple
    of_a_kind: float


def compare_operands(here, there):
    brief, original_brief = getattr(here, "brief", here), getattr(there, "brief", there)
    score = similarity(here, there)
    of_a_kind = OF_A_KIND if score == 0 and MEMBER.fullmatch(here) and MEMBER.fullmatch(there) else 0
    in_memory = SUM_IN_MEMORY * max(similarity(brief, there), similarity(here, original_brief))
    if in_memory > score:
        return Likeness(in_memory, places(brief), places(original_brief), of_a_kind)
    return Likeness(score, places(here), places(there), of_a_kind)


def find_moves(source, original):
    """The distances by which the original may have moved all members in these operands.

    MSVC goes through an array with a pointer to any part of an element, so that x, y and z are at -8, -4 and 0.
    A distance has to fit two members at least, and more than have the same offset already.
    """
    here, there = ({int(m[2], 16) for operand in side for m in MEMBER.finditer(operand)} for side in (source, original))
    moves = Counter((place - offset) % 2**32 for offset in here for place in there)
    return [distance for distance, count in moves.items() if count > max(moves[0], 1)]


def move_members(operand, distance):
    def moved(text):
        return MEMBER.sub(lambda m: f"{m[1]}+{(int(m[2], 16) + distance) % 2**32:x}", text)

    if not isinstance(operand, Operand):
        return moved(operand)
    return Operand(moved(operand), moved(operand.brief), operand.sign, operand.moment)


def pair_operands(source, original, signs=None):
    """Which operand is which: the mean similarity, and the pairings that have it.

    Of those, the signs and the places in memory tell which are the best, then the signs that the operands have
    themselves: a = (x1 - x) / d and b = (x - x0) / d in a * y0 + b * y1. Last come the places of the sums in them,
    then which operands were there first.
    """
    count = len(source)
    if count > MOST_PERMUTED:
        return pair_greedily([[compare_operands(here, there).score for there in original] for here in source])
    fits = list(try_pairings(source, original))
    in_place = max(fit.similarity for fit in fits)
    for distance in find_moves(source, original):
        fits += try_pairings([move_members(operand, distance) for operand in source], original)
    best = max(fit.score for fit in fits)
    ties = [fit for fit in fits if fit.score > best - TIE]
    if len(ties) > 1:
        evidence = [
            (
                -wrong_signs(*signs, fit.partners) if signs else 0,
                agreement(fit.pairs),
                -wrong_signs(*own_signs(source, original, signs), fit.partners),
                agreement(stored_places(source, original, fit.partners)),
                -swapped(source, original, fit.partners),
            )
            for fit in ties
        ]
        ties = [fit for fit, one in zip(ties, evidence) if one == max(evidence)]
    moved = ties[0].similarity
    score = max(in_place, min(moved, LEAST_SCORE + MOVED * (moved - LEAST_SCORE)))
    return score, list(dict.fromkeys(fit.partners for fit in ties))


class Pairing(NamedTuple):
    """A pairing of the operands, their mean similarity, and how well the pairing fits."""

    partners: tuple
    pairs: list
    similarity: float
    score: float


def try_pairings(source, original):
    likenesses = [[compare_operands(here, there) for there in original] for here in source]
    for pairing in itertools.permutations(range(len(source))):
        pairs = [row[there] for row, there in zip(likenesses, pairing)]
        score = sum(pair.score for pair in pairs)
        yield Pairing(pairing, pairs, score / len(source), score + sum(pair.of_a_kind for pair in pairs))


def own_signs(source, original, signs):
    """The signs of these operands with those that they have themselves: see Operand."""
    signs = signs or ([1] * len(source), [1] * len(original))
    return [
        [sign * getattr(operand, "sign", 1) for sign, operand in zip(own, operands)]
        for own, operands in zip(signs, (source, original))
    ]


def stored_places(source, original, partners):
    """The places in memory of these pairs of operands, for each sum within them where it was stored.

    One side may have computed a part of a sum, so that what the sums are made of does not tell which is which.
    """
    briefs = [(getattr(here, "brief", here), original[there]) for here, there in zip(source, partners)]
    return [Likeness(0, places(here), places(getattr(there, "brief", there)), 0) for here, there in briefs]


def swapped(source, original, partners):
    """How many pairs of operands came in another order than their partners."""
    moments = [
        [getattr(operand, "moment", None) for operand in (here, original[there])]
        for here, there in zip(source, partners)
    ]
    known = [pair for pair in moments if None not in pair]
    return sum((a - c) * (b - d) < 0 for (a, b), (c, d) in itertools.combinations(known, 2))


def pair_greedily(similarities):
    left = set(range(len(similarities)))
    pairing = []
    score = 0
    for row in similarities:
        best = max(left, key=lambda there: row[there])
        left.remove(best)
        pairing.append(best)
        score += row[best]
    return score / len(similarities), [tuple(pairing)]


def agreement(pairs):
    """How well the places in memory speak for these pairs of operands.

    The compilers put a variable at different addresses, but all parts of it are moved by the same distance. So
    this finds the distance that fits most parts of a variable, for one after the other. The more parts have
    the same distance, the less likely it is that they have it by chance. One part alone says nothing.
    """
    here = {(number, place) for number, pair in enumerate(pairs) for place in pair.here}
    there = {(number, place) for number, pair in enumerate(pairs) for place in pair.there}
    total = 0
    while True:
        moves = defaultdict(set)
        for number, place in here:
            for other, original in there:
                if number == other:
                    moves[place // VARIABLE_SIZE, original - place].add((number, original))
        if not moves:
            return total
        best = max(moves, key=lambda move: (len(moves[move]), move))
        if len(moves[best]) > 1:
            total += len(moves[best]) ** 2
        here = {(number, place) for number, place in here if place // VARIABLE_SIZE != best[0]}
        there -= moves[best]


def align_function(expressions, originals):
    """Lines up a function's chains: the total score, and for each expression that has one (partner, pairings).

    The original either calls an inline function or has all of it. So where one of its chains is found, the others
    are not in a call.
    """
    inlined = set()
    while True:
        total, partners = align_chains(expressions, originals, inlined)
        found = {copy for row in partners if is_chain(partners[row]) for copy in expressions[row].callable_names}
        called = {copy for row in partners if not is_chain(partners[row]) for copy in expressions[row].callable_names}
        if not found & called - inlined:
            return total, partners
        inlined |= found & called


def is_chain(partner):
    return not isinstance(partner[0], OriginalCall)


def align_chains(expressions, originals, inlined):
    fits = [[expression.fit(original, inlined) for original in originals] for expression in expressions]
    scores = [[fit.score for fit in row] for row in fits]
    rows, columns = list(range(len(expressions))), list(range(len(originals)))
    total, pairs = align(scores, rows, columns, LEAST_SCORE, LEAST_SCORE)
    more = pairs
    while more:  # what is left, in the order it has among itself
        rows = [row for row in rows if row not in more]
        columns = [column for column in columns if column not in more.values()]
        more = align(scores, rows, columns, LEAST_SCORE_MOVED, LEAST_SCORE)[1]
        pairs.update(more)
    return total, {row: (originals[column], fits[row][column].pairings) for row, column in pairs.items()}


def place_function(function, expressions, candidates):
    """The placement of each chain of a function, from the original's functions of its name."""
    if not candidates:
        return [Placement(function, e.chain.places, NO_FUNCTION) for e in expressions]
    alignments = [align_function(expressions, originals) for originals in candidates]
    _, pairs = max(alignments, key=lambda alignment: alignment[0])
    placements = []
    for number, expression in enumerate(expressions):
        status, order = place_expression(expression, *pairs.get(number, (None, None)))
        placements.append(Placement(function, expression.chain.places, status, order))
    for number, expression in enumerate(expressions):
        if placements[number].status == NO_CHAIN and len(expression.kept) >= 3:
            alike = [
                other
                for other, placement in enumerate(placements)
                if placement.status in (SAME, DIFFERS) and expressions[other].chain[1:3] == expression.chain[1:3]
            ]
            twin = nearest_twin(number, alike)
            if twin is not None:
                order = placements[twin].order
                placements[number] = Placement(function, expression.chain.places, compared(expression, order), order)
    return placements


def place_expression(expression, partner, pairings):
    """The status and order of a chain, from its partner in the original."""
    if not partner:
        if not 1 <= len(expression.kept) <= 2:
            return NO_CHAIN, None
        return SIMPLE, expression.with_neutral((0, 1) if len(expression.kept) == 2 else 0)
    if isinstance(partner, OriginalCall):
        return CALLED, None
    orders = expression.orders(partner, pairings)
    if len(orders) > 1:
        return AMBIGUOUS, None
    order = orders.pop()
    return compared(expression, order), order


def compared(expression, order):
    return SAME if normalized(expression.chain.order) == order else DIFFERS


def owners(units, places_of):
    """The functions that have an expression themselves, by its key: what to call for it instead."""
    found = defaultdict(set)
    for functions in units:
        for function in functions:
            for places in places_of(function):
                if all(places):
                    found[own_key(places)].add(source_name(function.name))
    return found


def callable_names(places, owned):
    """The functions that the original may call for an expression that is inlined here, by inlined copy."""
    return {copy: owned.get(key, set()) for copy, key in inlined_copies(places).items()}


def place_chains(units, originals):
    """The placement of every chain, with what find_originals() returns.

    An inline function that several units have is taken from the first.
    """
    owned = owners(units, lambda function: [chain.places for chain in function.chains])
    placements = []
    seen = set()
    for functions in units:
        for function in functions:
            if function.chains and function.name not in seen:
                seen.add(function.name)
                expressions = [Expression(chain, callable_names(chain.places, owned)) for chain in function.chains]
                found = [
                    sorted([*original.chains, *original.calls], key=lambda item: item.address)
                    for original in originals[function.name]
                    if original.chains
                ]
                placed = place_function(function.name, expressions, found)
                placements += [p._replace(sites=chain.sites) for p, chain in zip(placed, function.chains)]
    return placements
