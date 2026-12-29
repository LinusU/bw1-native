"""Puts what was found together as the table for tools/x87_single.py. See Orders there for how it is used."""
import json
from collections import Counter, defaultdict

from .matching import DIFFERS, SAME, SIMPLE
from .names import original_name, source_name
from .parts import parts
from .places import place_key


def order_tables(placements):
    """The orders by function and key, and by key alone for where the original called the inline function."""
    functions = {}
    anywhere = {}
    unknown = {}
    inside = defaultdict(Counter)  # for an expression without where it was inlined: how often each order is there
    numbers = defaultdict(Counter)
    for function, places, status, order, _ in placements:
        if not all(places):
            continue
        key = place_key(places)
        # A macro has several expressions at a place, which are numbered.
        number = numbers[function][key]
        numbers[function][key] += 1
        suffix = f" #{number}" if number else ""
        if status not in (SAME, DIFFERS, SIMPLE):
            if number:  # or the first one would seem to be the only one
                functions.setdefault(function, {})[key + suffix] = unknown[key + suffix] = None
            continue
        functions.setdefault(function, {})[key + suffix] = order
        anywhere[key + suffix] = order
        if status != SIMPLE and len({place[1:] for place in places}) == 1:
            inside[place_key({place[:1] for place in places}) + suffix][order] += 1
    add_parts(functions, numbers, placements)
    # What a function has itself is better than the most frequent order of where it was inlined.
    expressions = {key: orders.most_common(1)[0][0] for key, orders in inside.items()}
    return functions, unknown | expressions | anywhere


def add_parts(functions, numbers, placements):
    """Adds the parts of expressions that may be expressions of their own, unless there is one at the same places."""
    added = defaultdict(Counter)
    for function, places, status, order, sites in placements:
        if status not in (SAME, DIFFERS) or not all(places):
            continue
        for part, part_order in parts(sites, order):
            key = place_key(part)
            if numbers[function][key]:
                continue
            number = added[function][key]
            added[function][key] += 1
            functions[function][key + (f" #{number}" if number else "")] = part_order


def returning_names(units, returning):
    """The IR's names of the functions that return a number with all bits, from those in the executable."""
    names = {original_name(name) for name in returning}
    functions = {function.name for functions in units for function in functions}
    return sorted(name for name in functions if source_name(name) in names)


def write_table(path, placements, sines, returns, constants, inlined, factors):
    functions, expressions = order_tables(placements)
    sine_places = {key: use for uses in sines.values() for key, use in uses.items()}
    table = {
        "functions": functions,
        "expressions": expressions,
        "sines": sines,
        "sine_places": sine_places,
        "returns": returns,
        "constants": constants,
        "inlined": inlined,
        "factors": factors,
    }
    with path.open("w") as file:
        json.dump(table, file, indent=0, separators=(",", ":"))
