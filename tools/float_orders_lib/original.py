"""Reads all functions of the original, in several processes."""
import re
from functools import partial
from multiprocessing import Pool
from typing import NamedTuple

from .executable import Executable
from .expressions import SINES
from .names import original_name
from .x86_reader import RETURNED, FunctionReader

# The runtime library's functions. Calls of them count as sines themselves.
RUNTIME = re.compile(rf"__|_({'|'.join(sorted(SINES))})$")
CHUNK = 50  # functions for a process at a time


class OriginalCall(NamedTuple):
    address: int
    function: str


class OriginalFunction(NamedTuple):
    name: str
    chains: list
    sines: list
    calls: list  # of other functions that have chains or sines


# The executable, which each process opens for itself.
opened = None


def open_executable(path, symbols):
    global opened
    opened = Executable(path, symbols)


def read_function(address, returning):
    return FunctionReader(opened, address, returning).read()


def direct_calls(address):
    return opened.direct_calls(address)


def read_original(path, symbols, jobs):
    """Returns the functions with chains or sines, the names of those that return a number with all bits."""
    executable = Executable(path, symbols)
    addresses = executable.game_functions()
    returning = frozenset()
    with Pool(jobs, open_executable, (path, symbols)) as pool:
        calls = dict(zip(addresses, pool.map(direct_calls, addresses, CHUNK)))

        def read(some):
            return dict(zip(some, pool.map(partial(read_function, returning=returning), some, CHUNK)))

        functions = read(addresses)
        chains = {address: found for address, (found, _) in functions.items()}
        sines = {address: found for address, (_, found) in functions.items()}
        # A function that returns what one of these returned does so with all bits too.
        while found := returning_functions(executable, sines) - returning:
            returning |= found
            callers = [a for a in addresses if any(executable.name(target) in found for _, target in calls[a])]
            # Only for the sines: the chains stay those of the first reading.
            sines |= {address: found for address, (_, found) in read(callers).items()}
    relevant = {address for address in addresses if chains[address] or sines[address]}

    def relevant_calls(address):
        return [
            OriginalCall(place, original_name(executable.name(target)))
            for place, target in calls[address]
            if target in relevant
        ]

    functions = [
        OriginalFunction(executable.name(address), chains[address], sines[address], relevant_calls(address))
        for address in addresses
        if address in relevant
    ]
    return functions, returning


def returning_functions(executable, sines):
    names = {executable.name(address) for address, found in sines.items() if any(RETURNED in s.uses for s in found)}
    return {name for name in names if not RUNTIME.match(name)}
