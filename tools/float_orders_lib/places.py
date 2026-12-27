"""Places in the sources, by which tools/x87_single.py looks up an order.

A place is a tuple of (file, line, column): the operation, then the call of each function that it is inlined
in, up to the function that is compiled. The key of an expression has the places of all its operations. Orders
in tools/x87_single.py makes the same keys from another compile.
"""

STANDARD_LIBRARY = "c++/v1/"


def source_file(path):
    """The path below the last src folder, so that it does not depend on the checkout."""
    return ("/" + path).split("/src/")[-1].lstrip("/")


def place_key(places):
    """The key of an expression with operations at these places."""
    return " ".join(sorted("<".join(f"{file}:{line}:{column}" for file, line, column in place) for place in places))


def own_key(places):
    """The key without the standard library's functions, which two compiles need not inline alike."""
    return place_key([[step for step in place if STANDARD_LIBRARY not in step[0]] for place in places])


def inlined_copies(places):
    """The keys that an expression has inside each of the functions it was inlined with, if all of it was.

    They are by the copy of the function: the calls that lead to it.
    """
    if not all(places):
        return {}
    return {
        frozenset(place[-count:] for place in places): own_key({place[:-count] for place in places})
        for count in range(1, min(map(len, places)))
    }
