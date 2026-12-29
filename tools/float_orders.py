#!/usr/bin/env python3
"""Make the table of evaluation orders for tools/x87_single.py from the original executable.

The FPU rounds every operation to 24 bits, so a + b + c depends on which two are added first. MSVC does not
keep to the order of the sources: it chose one by its own rules at every place where an expression is compiled,
also for each place where an inline function went. So the order is read from the machine code:

1. original.py runs every function of the executable with symbols for its values, which gives its sums and
   products with the order of their operands. It also notes how the results of sines are kept: MSVC uses some
   with all the bits that the FPU has, and stores others as a float first. It also stores the negative of some.
2. units.py compiles the sources once more, for the original's processor, and ir_reader.py reads the same from
   the IR, with the place of each operation in the sources. Static functions without code of their own in the
   executable were inlined, so they are here as well.
3. overloads.py finds the functions in both. matching.py and sines.py pair what they compute by name of
   variable, offset and constant. constants.py finds the constants that MSVC gave another value than clang does,
   and those it merged with others.
4. table.py writes the orders by those places.

A place is a line and column, so the table has to be made again when the sources change. An expression that
is not in it is compiled in the order of the sources. The build is only asked for its commands, and does not
have to be up to date.

Usage: float_orders.py BUILD_DIR [-o OUT.json]. Needs pefile and capstone (.venv), LLVM's opt and,
beside it, its demanglers."""
import argparse
import contextlib
import pickle
import sys
import tempfile
from collections import Counter
from functools import partial
from multiprocessing import Pool
from pathlib import Path

from float_orders_lib.constants import original_constants, place_constants, place_factors
from float_orders_lib.ir_reader import read_unit
from float_orders_lib.matching import place_chains
from float_orders_lib.names import original_name
from float_orders_lib.original import read_original
from float_orders_lib.overloads import find_originals
from float_orders_lib.sines import place_sines
from float_orders_lib.table import returning_names, write_table
from float_orders_lib.units import compile_units, decomp_folder

ROOT = Path(__file__).resolve().parent.parent
VERSION = "BW1W120"
ORIGINAL = ROOT.parent / "bw1-decomp/orig" / VERSION / "runblack-decrypted.exe"  # as in frame_replay.py
OPT = Path("/opt/homebrew/opt/llvm@22/bin/opt")


def arguments():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("build", type=Path, help="build folder of the native game, for the commands that compile it")
    parser.add_argument("-o", "--output", type=Path, default=Path(__file__).with_name("float_orders.json"))
    parser.add_argument("--exe", type=Path, help="the original executable")
    parser.add_argument("--symbols", type=Path, help="its symbols.txt (default: of the decompilation that is built)")
    parser.add_argument("--opt", type=Path, default=OPT, help="LLVM's opt, not older than the compiler")
    parser.add_argument("-j", "--jobs", type=int, default=8, help="processes at a time (default: 8)")
    parser.add_argument("--keep", type=Path, metavar="DIR", help="keep the IR, and what was read, in this folder")
    return parser.parse_args()


def original_files(args, decomp):
    """The executable and its symbols. A worktree has the executable only below the decompilation's checkout."""
    executable = ORIGINAL if ORIGINAL.exists() else decomp / "orig" / VERSION / ORIGINAL.name
    return args.exe or executable, args.symbols or decomp / "config" / VERSION / "symbols.txt"


def read_sources(args, sources, folder, returning, constants):
    """What read_unit() returns, each for all units, the largest unit first."""
    files = compile_units(args.build.resolve(), sources, folder, args.jobs)
    names = {original_name(name) for name in returning}
    with Pool(args.jobs) as pool:
        return zip(*pool.map(partial(read_unit, opt=args.opt, returning=names, originals=constants), files, chunksize=1))


def summary(counts):
    return ", ".join(f"{count} {status}" for status, count in counts.most_common())


def main():
    args = arguments()
    decomp = decomp_folder(args.build)
    if args.keep:
        args.keep.mkdir(parents=True, exist_ok=True)
    with contextlib.nullcontext(args.keep) if args.keep else tempfile.TemporaryDirectory() as folder:
        # The sources come second: which of their functions return numbers with all bits is seen in the original.
        files = original_files(args, decomp)
        originals, returning = read_original(*files, args.jobs)
        numbers = original_constants(*files, args.jobs)
        print(f"Original: {len(originals)} functions with chains or sines")
        units, constants, inlined, factors = read_sources(args, decomp / "src", Path(folder) / "ir", returning, numbers)
        print(f"Sources: {len(units)} units with {sum(map(len, units))} such functions")
        if args.keep:
            (args.keep / "original.pickle").write_bytes(pickle.dumps((originals, returning)))
            (args.keep / "sources.pickle").write_bytes(pickle.dumps(units))
    originals = find_originals(units, originals, args.opt.parent)
    placements = place_chains(units, originals)
    print("Chains:", summary(Counter(placement.status for placement in placements)))
    sines, counts = place_sines(units, originals)
    print("Sines:", summary(counts))
    constants = place_constants(constants, numbers)
    print("Constants with another value:", len(constants))
    factors = place_factors(factors)
    print("Products with merged constants:", len(factors))
    inlined = sorted(set().union(*inlined))
    print("Static functions without code of their own:", len(inlined))
    write_table(args.output, placements, sines, returning_names(units, returning), constants, inlined, factors)
    print(f"Wrote {args.output}")


if __name__ == "__main__":
    sys.exit(main())
