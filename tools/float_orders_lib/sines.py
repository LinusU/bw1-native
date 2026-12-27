"""Finds how the original keeps the result of every sine and the like: with all bits, or stored as a float."""
from collections import Counter, defaultdict
from typing import NamedTuple

from .alignment import align, nearest_twin, similarity, unmistakable
from .expressions import NEGATED_SINE
from .matching import callable_names, owners
from .names import original_name, source_name
from .original import OriginalCall
from .places import own_key
from .x86_reader import RETURNED, STORED, USED

# Two sines are worth this more than their arguments have in common, so that every one gets a partner.
SINE_SCORE = 1
# A call of the function that the sources have inlined: a little better than the best sine.
CALL_SCORE = 2.02
UNFIT = -1


class OriginalUse(NamedTuple):
    """A sine of the original, and how its result was kept."""

    address: int
    function: str
    signature: str
    use: str


def original_uses(function):
    """The sines of a function with the names and signatures that they have in the sources."""
    uses = []
    for sine in function.sines:
        # A result that is stored and used has all bits where it is used.
        use = USED if sine.uses & {USED, RETURNED} else STORED
        name, signature = sine.function, sine.signature
        if signature == "call":
            name = original_name(name)
        elif name == "atan2" and signature.endswith(",c1)"):  # what the FPU has for atan
            name, signature = "atan", signature.replace("atan2(", "atan(", 1)
        uses.append(OriginalUse(sine.address, name, signature, use))
    return uses


def by_address(item):
    """The order of the code. A call that returns a sine is there twice."""
    return item.address, "call" if isinstance(item, OriginalCall) else item.function


def pair_sines(sines, names, originals):
    """Lines up a function's sines: the total score, and the number of the partner for each that has one.

    `names` has the inline functions that each of the sines is in.
    """

    def score(row, original):
        if isinstance(original, OriginalCall):
            return CALL_SCORE if original.function in names[row] else UNFIT
        if sines[row].function != original.function:
            return UNFIT
        return SINE_SCORE + similarity(sines[row].signature, original.signature)

    scores = [[score(row, original) for original in originals] for row in range(len(sines))]
    # MSVC computes some in another order, so only those that could be mistaken go by it.
    clear = unmistakable(
        [sine.signature for sine in sines],
        ["" if isinstance(original, OriginalCall) else original.signature for original in originals],
    )
    rows = [row for row in range(len(sines)) if row not in clear]
    columns = [column for column in range(len(originals)) if column not in clear.values()]
    total, pairs = align(scores, rows, columns, least=0, cost=0)
    total += sum(scores[row][column] for row, column in clear.items())
    pairs |= clear
    free = [column for column in range(len(originals)) if column not in pairs.values()]
    for row in range(len(sines)):
        if row not in pairs and free:  # one that MSVC moved
            best = max(free, key=lambda column: (scores[row][column], -column))
            if scores[row][best] > SINE_SCORE:
                pairs[row] = best
                free.remove(best)
    return total, pairs


def place_sines(units, originals):
    """How each function's sines are kept, by their places: {function: {key: use}}, and how many of each there are."""
    candidates = defaultdict(list)
    for original in originals:
        if original.sines:
            candidates[original_name(original.name)].append(original)
    owned = owners(units, lambda function: [{sine.place} for sine in function.sines])
    table = {}
    counts = Counter()
    seen = set()
    for functions in units:
        for function in functions:
            if not function.sines or function.name in seen:
                continue
            seen.add(function.name)
            found = candidates.get(source_name(function.name))
            if not found:
                counts["no function"] += len(function.sines)
                continue
            uses = place_function(function.sines, found, owned, counts)
            if uses:
                table[function.name] = uses
    return table, counts


def place_function(sines, candidates, owned, counts):
    """The uses of one function's sines by their keys, from the original's functions of its name."""
    names = [set().union(*callable_names({sine.place}, owned).values()) for sine in sines]
    lists = [original_uses(candidate) for candidate in candidates]
    if len(candidates) == 1:  # overloads are told apart by their sines alone
        lists[0] = sorted(lists[0] + candidates[0].calls, key=by_address)
    alignments = [(*pair_sines(sines, names, originals), originals) for originals in lists]
    _, pairs, originals = max(alignments, key=lambda alignment: alignment[0])
    partners = {row: originals[column] for row, column in pairs.items()}
    uses = {}
    numbers = Counter()  # how many sines were at a place before: a macro has several
    for row, sine in enumerate(sines):
        if not sine.place:
            counts["no place"] += 1
            continue
        key = own_key({sine.place}) + (f" {NEGATED_SINE}" if sine.function == NEGATED_SINE else "")
        numbered = f"{key} #{numbers[key]}" if numbers[key] else key
        numbers[key] += 1
        partner = partners.get(row)
        if isinstance(partner, OriginalCall):
            counts["called"] += 1
            continue
        if not partner:
            alike = [
                other
                for other, use in partners.items()
                if not isinstance(use, OriginalCall) and sines[other][:2] == sine[:2]
            ]
            twin = nearest_twin(row, alike)
            if twin is None:
                counts["no partner"] += 1
                continue
            partner = partners[twin]
        uses[numbered] = partner.use
        counts[partner.use] += 1
    return uses
