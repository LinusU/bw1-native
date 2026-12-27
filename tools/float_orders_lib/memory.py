"""What both readers know about memory, on the way through a function's blocks.

A block starts with the memory of the first block before it that was read. The others may leave something else
there, which is only known after all blocks were read. So the readers go round again, with a note of what
depends on the way, until there is nothing new.
"""


def signatures(memory):
    return {location: value.signature() for location, value in memory.items()}


def merge_memory(merged, end, start):
    """Compares memory at the end of a block with the signatures at the start of the next one.

    Notes in `merged` each location that differs: True if there is another value, and False if nothing is known
    about it on one of the ways. Returns whether any of that is new.
    """
    changed = False
    for location, signature in start.items():
        known = location in end
        if signature.startswith("u") or known and end[location].signature() == signature:
            continue
        if merged.get(location) not in (known, False):
            merged[location] = known
            changed = True
    return changed


def apply_merged(memory, merged, unknown):
    """Changes the memory at the start of a block to what is true on all ways.

    `unknown` makes the value for a location that has several.
    """
    for location, known in merged.items():
        if known:
            memory[location] = unknown(location)
        else:
            memory.pop(location, None)
