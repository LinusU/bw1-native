#!/usr/bin/env python3
"""Compiler launcher for the game's sources: compile floating point as the original's compiler did.

Direct3D 7 puts the FPU in single precision, so the original rounds every double operation to 24
bits. Rounding a 53-bit result to 24 bits gives the same number as computing it with 24 in the first
place, for the four operations and the square root. Clang has no option for this, so the compiler
writes its IR, each such operation gets a rounding, and the compiler continues from there.

A function that runs before there is a Direct3D device computes with 53 bits, floats included. Those
marked BW1_X87_DOUBLE_PRECISION (bw1_native_prelude.h) are left alone.

Conversions to integers follow MSVC's _ftol, which stores 64 bits and returns the low 32: a negative
number converted to an unsigned type wraps, and one that does not fit in 64 bits (such as x / 0.0f)
becomes 0. AArch64 returns the nearest number of the type instead.

Integers and the results of sines and the like enter the FPU with more than 24 bits, and an operation
that uses them directly rounds only its own result. Those operations are computed as doubles here, which
is exact enough: for a 32-bit integer and a float it differs once in about 2^29 times.

A division by a literal is a multiplication by its reciprocal in the original, but one by a constant
variable is a division. The IR has a number for both, so the source at the operator tells which it is.

The sum or product of three operands or more depends on which two come first, and the original's compiler
chose that by its own rules, differently at each place an inline function went to. The table
float_orders.json, which float_orders.py makes from the original executable, has the order at each place.
Inline functions are therefore inlined first, as the original's compiler did.

A float variable that holds a sine is a register of the FPU in some places of the original, with all bits
of the sine, and memory in others, which rounds it. The table has this for each call too.

A function that returns such a result leaves it in the FPU with all its bits, whatever its type says. The
ones that do are in the table as well. They put the whole number in bw1_x87_result for their callers.

Usage: x87_single.py COMPILER ARGS... -o OUT.o -c SOURCE"""
import json
import math
import re
import struct
import subprocess
import sys
from pathlib import Path

LINE = re.compile(r"^  (%[\w.$\"-]+) = (.*?)((?:, ![\w.]+ !\d+)*)$")
OPERATION = re.compile(r"(f(?:add|sub|mul|div)) (?:\w+ )*?(float|double) (\S+), (\S+)$")
SQUARE_ROOT = re.compile(r"(?:tail |notail )?call (?:\w+ )*?double @(?:sqrt|llvm\.sqrt\.f64)\(.*$")
SINGLE_ROOT = re.compile(r"(?:tail |notail )?call (?:\w+ )*?float @(?:sqrtf|llvm\.sqrt\.f32|_ZNSt3__16__math4sqrtB\w+Ef)\(float (?:\w+ )*(\S+)\)")
COMPARISON = re.compile(r"fcmp (?:fast )?(\w+) (float|double) (\S+), (\S+)$")
CONVERSION = re.compile(r"fpto([su])i (float|double) (\S+) to i(\d+)$")
FROM_INTEGER = re.compile(r"([su]itofp) (?:\w+ )*(i\d+) (\S+) to float$")
VARIABLE = re.compile(r"^  (%[\w.$\"-]+) = alloca float\b")
STORE = re.compile(r"^  store float (\S+), ptr (%[\w.$\"-]+)((?:, .*)?)$")
LOAD = re.compile(r"load float, ptr (%[\w.$\"-]+)((?:, .*)?)$")
WIDER = re.compile(r"fpext float (\S+) to double$")
NARROWER = re.compile(r"fptrunc double (\S+) to float$")
NEGATION = re.compile(r"fneg (?:\w+ )*float (\S+)$")
FUNCTIONS = "cos|sin|tan|acos|asin|atan|atan2|exp|log|log10|pow"
SINE = re.compile(rf"(?:tail |notail )?call (?:\w+ )*?double @(?:llvm\.)?(?:{FUNCTIONS})(?:\.f64)?\(.*$")
# Those that do arithmetic between their transcendental instructions, which is rounded too (compat/src/x87_math.cpp).
ROUNDED = re.compile(r"@(?:llvm\.)?(exp|pow|acos|asin)(?:\.f64)?\(")
# What C++ and C call them, and clang's intrinsics for them.
FLOAT_CALL = re.compile(
    rf"(?:tail |notail )?call (?:\w+ )*?float @(?:(?P<c>{FUNCTIONS})f|llvm\.(?P<llvm>{FUNCTIONS})\.f32"
    rf"|_ZNSt3__16__math\d+(?P<std>{FUNCTIONS})B\w+Ef+)\((?P<arguments>[^()]*)\)"
)
NAMED_CALL = re.compile(r"(?:tail |notail )?call (?:\w+ )*?float @([\w.$]+)\(")
RETURN = re.compile(r"^  ret float (%[\w.$\"-]+)")
RESULT = "@bw1_x87_result"
FTOL = """
define internal i64 @x87_ftol(double %x) alwaysinline {
  %size = call double @llvm.fabs.f64(double %x)
  %fits = fcmp olt double %size, 0x43E0000000000000
  %kept = select i1 %fits, double %x, double 0xC3E0000000000000
  %result = fptosi double %kept to i64
  ret i64 %result
}
"""
FUNCTION = re.compile(r"^define .*?@(\"[^\"]+\"|[\w.$-]+)\(.*?^}$", re.MULTILINE | re.DOTALL)
MARK = "x87 double precision"
# The options the second step needs: those that select code generation, not the language.
CODE_OPTIONS = re.compile(r"-(?:O\w*|g\w*|arch|m\w.*|f(?!no-access|ms-|delayed|short-wchar|signed-char)[\w=-]+|isysroot|target|pipe)$")
WITH_ARGUMENT = {"-arch", "-isysroot", "-target"}


def marked_functions(ir):
    """The names of the functions annotated with MARK."""
    text = re.search(rf'^(@[\w.]+) = .*c"{MARK}\\00"', ir, re.MULTILINE)
    table = re.search(r"^@llvm\.global\.annotations = .*$", ir, re.MULTILINE)
    if not text or not table:
        return set()
    return set(re.findall(rf"ptr @([^ ,]+), ptr {re.escape(text[1])},", table[0]))


class Source:
    """The source text behind the IR's debug locations."""

    def __init__(self, ir):
        self.locations = {
            m[1]: (int(m[2]), int(m[3]), m[4])
            for m in re.finditer(r"^!(\d+) = !DILocation\(line: (\d+), column: (\d+), scope: !(\d+)", ir, re.MULTILINE)
        }
        scope = r"^!(\d+) = (?:distinct )?!DI(?:Subprogram|LexicalBlock\w*)\(.*?file: !(\d+)"
        self.scopes = {m[1]: m[2] for m in re.finditer(scope, ir, re.MULTILINE)}
        file = r'^!(\d+) = !DIFile\(filename: "([^"]*)", directory: "([^"]*)"'
        self.files = {m[1]: Path(m[3]) / m[2] for m in re.finditer(file, ir, re.MULTILINE)}
        self.text = {}

    def after(self, debug):
        """The source from a location on, as far as the end of the next line."""
        match = re.search(r"!dbg !(\d+)", debug)
        if not match or match[1] not in self.locations:
            return ""
        line, column, scope = self.locations[match[1]]
        path = self.files.get(self.scopes.get(scope))
        if path not in self.text:
            self.text[path] = path.read_text("latin1").split("\n") if path else []
        return "\n".join(self.text[path][line - 1 : line + 1])[max(column - 1, 0) :]


def divides_by_variable(source):
    """Whether this source, from the division on, divides by a constant variable (named InCamelCase)."""
    if not source.startswith("/"):
        # A macro's use, which has the division among its arguments.
        statement = source.split(";")[0]
        return bool(re.search(r"/ *[A-Z][A-Z0-9]*[a-z]", statement))
    divisor = re.sub(r"^/=?\s*(\((float|double)\)\s*)?", "", source)
    end = 0
    if divisor.startswith("("):
        depth = 0
        for end, character in enumerate(divisor):
            depth += {"(": 1, ")": -1}.get(character, 0)
            if not depth:
                break
    else:
        end = re.match(r"-?(\w+::)*[\w.]*", divisor).end()
    names = re.findall(r"\b[A-Za-z_]\w*", divisor[: end + 1])
    return any(re.search(r"[a-z]", name) and name not in ("float", "double", "long", "int") for name in names)


def reciprocal(kind, constant):
    """The factor that replaces a division by this constant of the IR, or None to divide."""
    if constant.startswith("0x"):
        divisor = struct.unpack(">d", bytes.fromhex(constant[2:]))[0]
    else:
        divisor = float(constant)
    if not divisor or math.isinf(divisor) or math.isnan(divisor):
        return None
    factor = 1 / divisor
    if kind == "float":
        factor = struct.unpack("<f", struct.pack("<f", factor))[0]
    return "0x" + struct.pack(">d", factor).hex().upper()


class Function:
    """Rewrites the floating point of one function's IR."""

    def __init__(self, double_precision, used, source, sine, returning, returns_all):
        self.returning = returning  # the functions that return numbers with all bits
        self.returns_all = returns_all  # whether this is one of them
        self.source = source
        self.sine = sine  # "used" or "stored" for the location of a call: whether its result kept all bits
        self.kept = set()  # the results that did, and what they were assigned to
        self.variables = set()  # float variables that hold them, which get a double variable beside them
        self.double_precision = double_precision
        self.used = used  # the C functions called, for their declarations
        self.wide = {}  # float values that the FPU holds with more bits: the double with all of them

    def operand(self, kind, value, base, name, lines):
        """The double for an operand, which may be wider than its type says."""
        if kind == "double" or not value.startswith("%"):
            return value
        if value in self.wide:
            return self.wide[value]
        lines.append(f'  %"{base}.{name}" = fpext float {value} to double')
        return f'%"{base}.{name}"'

    def beside(self, variable):
        return '%"' + variable.replace('"', "")[1:] + '.all"'

    def rewrite(self, lines):
        """The rewritten lines. What is assigned to a variable may reach another one, so this goes round again."""
        candidates = {m[1] for line in lines if (m := VARIABLE.match(line))}
        for line in lines:
            if not (VARIABLE.match(line) or STORE.match(line) or (m := LINE.match(line)) and LOAD.match(m[2])):
                if "llvm.lifetime" not in line and "#dbg_" not in line:
                    candidates.difference_update(re.findall(r"%[\w.$\"-]+", line))
        while True:
            self.wide, self.kept, self.calls = {}, set(), {}
            result = [line for text in lines for line in self.line(text)]
            holders = {m[2] for line in lines if (m := STORE.match(line)) and m[1] in self.kept} & candidates
            if holders <= self.variables:
                return result
            self.variables |= holders

    def line(self, text):
        if (m := STORE.match(text)) and m[2] in self.variables:
            lines = []
            value = self.wide.get(m[1])
            if not value:
                base = f"{m[2].replace(chr(34), '')[1:]}.store{len(self.calls)}"
                self.calls[base] = 0
                value = f'%"{base}"'
                lines.append(f"  {value} = fpext float {m[1]} to double")
            return [text, *lines, f"  store double {value}, ptr {self.beside(m[2])}"]
        if (m := VARIABLE.match(text)) and m[1] in self.variables:
            return [text, f"  {self.beside(m[1])} = alloca double"]
        if self.returns_all and (m := RETURN.match(text)):
            lines = []
            value = self.operand("float", m[1], "return", "all", lines)
            return [*lines, f"  store double {value}, ptr {RESULT}", text]
        match = LINE.match(text)
        if not match:
            return [text]
        name, body, debug = match.groups()
        base = name.replace('"', "")[1:]
        lines = []
        if (m := LOAD.match(body)) and m[1] in self.variables:
            self.wide[name] = self.beside(name)
            self.kept.add(name)
            return [text, f"  {self.beside(name)} = load double, ptr {self.beside(m[1])}"]
        if m := CONVERSION.match(body):
            sign, kind, value, bits = m.groups()
            value = self.operand(kind, value, base, "double", lines)
            lines.append(f'  %"{base}.ftol" = call i64 @x87_ftol(double {value}){debug}')
            if int(bits) < 64:
                return lines + [f'  {name} = trunc i64 %"{base}.ftol" to i{bits}']
            # A long, which has 32 bits in the original.
            lines.append(f'  %"{base}.long" = trunc i64 %"{base}.ftol" to i32')
            return lines + [f'  {name} = {sign.replace("u", "z")}ext i32 %"{base}.long" to i64']
        if (m := OPERATION.match(body)) and m[1] == "fdiv" and re.match(r"[-0-9]", m[4]) and m[3].startswith("%"):
            factor = reciprocal(m[2], m[4])
            if factor and not divides_by_variable(self.source.after(debug)):
                body = f"fmul {m[2]} {m[3]}, {factor}"
                text = f"  {name} = {body}{debug}"
        if self.double_precision:
            return [text]
        if m := OPERATION.match(body):
            operation, kind, *values = m.groups()
            if kind == "float" and not any(v in self.wide for v in values):
                return [text]
            left, right = (self.operand(kind, v, base, n, lines) for v, n in zip(values, ("left", "right")))
            lines.append(f'  %"{base}.wide" = {operation} double {left}, {right}{debug}')
            if kind == "float":
                return lines + [f'  {name} = fptrunc double %"{base}.wide" to float']
            lines.append(f'  %"{base}.single" = fptrunc double %"{base}.wide" to float')
            return lines + [f'  {name} = fpext float %"{base}.single" to double']
        if SQUARE_ROOT.match(body):
            return [
                f'  %"{base}.wide" = {body}{debug}',
                f'  %"{base}.single" = fptrunc double %"{base}.wide" to float',
                f'  {name} = fpext float %"{base}.single" to double',
            ]
        if (m := SINGLE_ROOT.match(body)) and m[1] in self.wide:
            self.used.add(("llvm.sqrt.f64", 1))
            return [
                f'  %"{base}.wide" = call double @llvm.sqrt.f64(double {self.wide[m[1]]}){debug}',
                f'  {name} = fptrunc double %"{base}.wide" to float',
            ]
        if (m := COMPARISON.match(body)) and m[2] == "float" and (m[3] in self.wide or m[4] in self.wide):
            left, right = (self.operand("float", v, base, n, lines) for v, n in ((m[3], "left"), (m[4], "right")))
            return lines + [f"  {name} = fcmp {m[1]} double {left}, {right}{debug}"]
        if (m := WIDER.match(body)) and m[1] in self.wide:
            return [f"  {name} = bitcast double {self.wide[m[1]]} to double"]
        wide = f'%"{base}.all"'
        if m := FROM_INTEGER.match(body):
            self.wide[name] = wide
            return [f"  {wide} = {m[1]} {m[2]} {m[3]} to double", text]
        if SINE.match(body):
            if m := ROUNDED.search(body):
                self.used.add((f"bw1_single_{m[1]}", 2 if m[1] == "pow" else 1))
                body = body.replace(m[0], f"@bw1_single_{m[1]}(")
                text = text.replace(m[0], f"@bw1_single_{m[1]}(")
            how = self.sine(debug)
            if how == "used":
                self.kept.add(name)
            elif how == "stored":
                return [
                    f'  %"{base}.wide" = {body}{debug}',
                    f'  %"{base}.single" = fptrunc double %"{base}.wide" to float',
                    f'  {name} = fpext float %"{base}.single" to double',
                ]
            return [text]
        if (m := NARROWER.match(body)) and m[1].startswith("%"):
            self.wide[name] = m[1]
            if m[1] in self.kept:
                self.kept.add(name)
            return [text]
        if (m := NEGATION.match(body)) and m[1] in self.wide:
            self.wide[name] = wide
            if m[1] in self.kept:
                self.kept.add(name)
            return [f"  {wide} = fneg double {self.wide[m[1]]}", text]
        if (m := NAMED_CALL.match(body)) and m[1] in self.returning:
            how = self.sine(debug)
            if how == "used":
                self.kept.add(name)
            if how != "stored":
                self.wide[name] = wide
            return [text, f"  {wide} = load double, ptr {RESULT}"]
        if m := FLOAT_CALL.match(body):
            function = m["c"] or m["llvm"] or m["std"]
            values = [a.split()[-1] for a in m["arguments"].split(",")]
            arguments = [self.operand("float", v, base, f"argument{i}", lines) for i, v in enumerate(values)]
            if ROUNDED.match(f"@{function}("):
                function = f"bw1_single_{function}"
            self.used.add((function, len(values)))
            lines.append(f'  {wide} = call double @{function}({", ".join("double " + a for a in arguments)}){debug}')
            how = self.sine(debug)
            if how != "stored":
                self.wide[name] = wide
            if how == "used":
                self.kept.add(name)
            return lines + [f"  {name} = fptrunc double {wide} to float"]
        return [text]


def as_original(ir):
    """The IR with the arithmetic of the original: see the top of this file."""
    marked = marked_functions(ir)
    used = set()
    source = Source(ir)
    orders = Orders(ir)

    def function(match):
        rewriter = Function(
            match[1] in marked, used, source, orders.sines(match[1]), orders.returning, match[1] in orders.returning
        )
        lines = match[0].split("\n")
        if match[1] not in marked:
            lines = orders.rewrite(match[1], lines)
        lines = rewriter.rewrite(lines)
        return "\n".join(lines)

    ir = FUNCTION.sub(function, ir)
    if RESULT in ir:
        ir += f"{RESULT} = external thread_local global double\n"
    if "@x87_ftol(" in ir:
        ir += FTOL
        used.add(("llvm.fabs.f64", 1))
    for name, count in sorted(used):
        if not re.search(rf"^(?:declare|define) .*@{re.escape(name)}\(", ir, re.MULTILINE):
            ir += f'declare double @{name}({", ".join(["double"] * count)})\n'
    return ir


INLINABLE = re.compile(r"^define [^\n]*\) (?:[^\n]*? )?#(\d+) [^\n]*\{$", re.MULTILINE)
ORDERS = Path(__file__).with_name("float_orders.json")
DEFINITION = re.compile(r"  (%[\w.$\"-]+) = (.*?)(?:, !dbg !(\d+))?(?:, ![\w.]+ !\d+)*$")
CAST = re.compile(r"fp(?:ext|trunc) (?:\w+ )*?(float|double) (\S+) to (float|double)$")


def inline_as_original(ir):
    """Marks every function that was inline in the source for inlining. The others have the attribute noinline."""
    groups = set(INLINABLE.findall(ir))

    def attributes(match):
        if match[1] not in groups or re.search(r"\b(noinline|optnone|alwaysinline)\b", match[2]):
            return match[0]
        return f"attributes #{match[1]} = {{ alwaysinline {match[2].replace('inlinehint ', '')}"

    return re.sub(r"^attributes #(\d+) = \{ (.*)$", attributes, ir, flags=re.MULTILINE)


def operand_count(order):
    return 1 if isinstance(order, int) else operand_count(order[0]) + operand_count(order[1])


class Orders:
    """Rebuilds sums and products with the associations of the original."""

    def __init__(self, ir):
        table = json.loads(ORDERS.read_text()) if ORDERS.exists() else {"functions": {}, "expressions": {}}
        self.functions, self.expressions = table["functions"], table["expressions"]
        self.sine_functions, self.sine_places = table.get("sines", {}), table.get("sine_places", {})
        self.returning = set(table.get("returns", []))
        location = r"^!(\d+) = (?:distinct )?!DILocation\(line: (\d+), column: (\d+), scope: !(\d+)(?:, inlinedAt: !(\d+))?"
        self.locations = {m[1]: m.groups()[1:] for m in re.finditer(location, ir, re.MULTILINE)}
        scope = r"^!(\d+) = (?:distinct )?!DI(?:Subprogram|LexicalBlock\w*)\(.*?file: !(\d+)"
        self.scopes = {m[1]: m[2] for m in re.finditer(scope, ir, re.MULTILINE)}
        file = r'^!(\d+) = !DIFile\(filename: "([^"]*)"'
        self.files = {m[1]: ("/" + m[2]).split("/src/")[-1].lstrip("/") for m in re.finditer(file, ir, re.MULTILINE)}
        self.numbers = {}  # how many expressions a function had at a place so far: a macro has several

    def place(self, location):
        """Where an operation is in the source, then where each function it is in was inlined."""
        places = []
        while location in self.locations:
            line, column, scope, location = self.locations[location]
            places.append(f"{self.files.get(self.scopes.get(scope), '?')}:{line}:{column}")
        return places

    def sines(self, name):
        """What says how the original kept the result of a sine in this function."""
        calls = {}
        known = self.sine_functions.get(name.strip('"'), {})

        def kept(debug):
            location = re.search(r"!dbg !(\d+)", debug)
            if not location:
                return None
            if location[1] not in calls:
                key = [p for p in self.place(location[1]) if "c++/v1/" not in p]
                number = sum(k == key for k, _ in calls.values())
                suffix = f" #{number}" if number else ""
                how = known.get("<".join(key) + suffix)
                for outer in range(1, len(key)):
                    how = how or self.sine_places.get("<".join(key[:-outer]) + suffix)
                calls[location[1]] = (key, how)
            return calls[location[1]][1]

        return kept

    def order(self, name, places, count):
        """The order for an expression with this many operands, as a tree of their numbers."""
        key = " ".join(sorted({"<".join(p) for p in places}))
        number = self.numbers.get((name, key), 0)
        self.numbers[name, key] = number + 1
        suffix = f" #{number}" if number else ""
        exact = self.functions.get(name.strip('"'), {}).get(key + suffix)
        if exact and operand_count(exact) == count:
            return exact
        # Not found inside this function: the original may have called one of the inline functions instead.
        for outer in range(1, min(map(len, places))):
            key = " ".join(sorted({"<".join(p[:-outer]) for p in places}))
            order = self.expressions.get(key + suffix)
            if order and operand_count(order) == count:
                return order
        # The same inline function may have fewer operands elsewhere, where some are constants.
        order = self.expressions.get(" ".join(sorted({p[0] for p in places})) + suffix)
        return order if order and operand_count(order) == count else None

    def rewrite(self, name, lines):
        definitions, uses = {}, {}
        for number, text in enumerate(lines):
            if match := DEFINITION.match(text):
                definitions[match[1]] = (number, match[2], match[3])
            for value in re.findall(r"%[\w.$\"-]+", text.split(" = ", 1)[-1]):
                uses[value] = uses.get(value, 0) + 1

        def operation(value, kinds):
            """The definition of a value that is part of a sum or product, seen through conversions."""
            seen = []
            while value in definitions and (cast := CAST.match(definitions[value][1])):
                seen.append(value)
                value = cast[2]
            match = value in definitions and OPERATION.match(definitions[value][1])
            return (value, match, seen) if match and match[1] in kinds else (value, None, seen)

        def flatten(value, kinds, sign, root):
            inner, match, casts = operation(value, kinds)
            if not match or not root and any(uses.get(v) != 1 for v in [*casts, inner]):
                return [(sign, value)], [], []
            left = flatten(match[3], kinds, sign, False)
            right = flatten(match[4], kinds, -sign if match[1] == "fsub" else sign, False)
            place = self.place(definitions[inner][2])
            dead = [] if root else [*casts, inner]
            return left[0] + right[0], [place, *left[1], *right[1]], dead + left[2] + right[2]

        inside, found, replaced = set(), [], {}
        for value, (number, body, debug) in reversed(definitions.items()):
            match = OPERATION.match(body)
            if value in inside or not match or match[1] == "fdiv":
                continue
            kinds = ("fmul",) if match[1] == "fmul" else ("fadd", "fsub")
            operands, places, dead = flatten(value, kinds, 1, True)
            inside.update(dead)
            if len(operands) < 3 or not all(places):
                continue
            found.append((value, operands, places, dead))
        for value, operands, places, dead in reversed(found):
            number, body, debug = definitions[value]
            match = OPERATION.match(body)
            kinds = ("fmul",) if match[1] == "fmul" else ("fadd", "fsub")
            order = self.order(name, places, len(operands))
            if not order:
                continue
            note = f", !dbg !{debug}" if debug else ""
            base = value.replace('"', "")[1:]
            text = []

            def build(tree):
                if isinstance(tree, int):
                    sign, operand = operands[tree]
                    if not operand.startswith("%"):
                        return sign, operand
                    if self.kind(operand, definitions) == "double":
                        return sign, operand
                    text.append(f'  %"{base}.operand{tree}" = fpext float {operand} to double{note}')
                    return sign, f'%"{base}.operand{tree}"'
                (left_sign, left), (right_sign, right) = build(tree[0]), build(tree[1])
                result = f'%"{base}.order{len(text)}"'
                if kinds == ("fmul",):
                    kind, sign = "fmul", 1
                elif left_sign == right_sign:
                    kind, sign = "fadd", left_sign
                else:
                    kind, sign = "fsub", 1
                    if left_sign < 0:
                        left, right = right, left
                text.append(f"  {result} = {kind} double {left}, {right}{note}")
                return sign, result

            sign, result = build(order)
            if sign < 0:
                text.append(f'  %"{base}.negated" = fneg double {result}{note}')
                result = f'%"{base}.negated"'
            if match[2] == "float":
                text.append(f"  {value} = fptrunc double {result} to float{note}")
            else:
                text.append(f"  {value} = fadd double {result}, -0.0{note}")
            replaced[number] = text
            for unused in dead:
                replaced[definitions[unused][0]] = []
        return [text for number, line in enumerate(lines) for text in replaced.get(number, [line])]

    def kind(self, value, definitions):
        """The type of a value: float or double."""
        body = definitions[value][1] if value in definitions else ""
        if cast := CAST.match(body):
            return cast[3]
        if match := OPERATION.match(body):
            return match[2]
        if match := re.match(r"(?:[su]itofp .* to |load (?:volatile )?|phi |fneg |bitcast .* to |extractvalue .*|(?:tail |notail )?(?:call|invoke) (?:\w+ )*?|select i1 \S+, )(float|double)", body):
            return match[1]
        raise ValueError(f"No type for {value}: {body}")


# Functions of the original where it matters how far other threads have come, which a replay therefore calls
# at their recorded times. The audio library (LHaudiodllR.dll, at the address it was loaded to) looks at which
# sounds are playing, and the mixer ends those on its own threads. A movie's timer waits for the video section.
REPLAY_CALLS = {
    "_Z17EnterVideoSectionv": 0x00844C80,
    "_Z17LeaveVideoSectionv": 0x00844CA0,
    "_ZN14LH_AudioSystem19LHSampleGetFreeSlotEP20LH_SamplePlayOptionsPiS2_": 0x10081020,
    "_ZN14LH_AudioSystem12LHSampleStopEP12LH_AudioBankmm": 0x10082C50,
    "_ZN14LH_AudioSystem12LHSampleStopEP13LH_SampleInfo": 0x10082DF0,
    "_ZN14LH_AudioSystem17LHSampleIsPlayingEP12LH_AudioBankmm": 0x10083ED0,
    "_ZN14LH_AudioSystem17LHSampleIsPlayingEP12LH_AudioBankmmPP13LH_SampleInfo": 0x10083F10,
    "_ZN14LH_AudioSystem15LHSampleGetInfoEP12LH_AudioBankmm": 0x10083F60,
    "_ZN14LH_AudioSystem17LHSampleIsPlayingEP12LH_AudioBankm": 0x10083FB0,
    "_ZN14LH_AudioSystem17LHSampleIsPlayingEP12LH_AudioBankmPP13LH_SampleInfo": 0x10084010,
    "_ZN14LH_AudioSystem17LHSampleIsPlayingEP13LH_SampleInfo": 0x10084070,
}

def with_replay_calls(ir):
    if not any(name in ir for name in REPLAY_CALLS):
        return ir
    lines = []
    for line in ir.split("\n"):
        lines.append(line)
        if line.startswith("define ") and (name := line.split("@", 1)[1].split("(", 1)[0]) in REPLAY_CALLS:
            lines.append(f"  call void @bw1_replay_call(i32 {REPLAY_CALLS[name]})")
    return "\n".join(lines) + "\ndeclare void @bw1_replay_call(i32)\n"


def code_options(args):
    kept = []
    for i, arg in enumerate(args):
        if CODE_OPTIONS.match(arg):
            kept += args[i : i + 2] if arg in WITH_ARGUMENT else [arg]
    return kept


def main():
    compiler, *args = sys.argv[1:]
    output = Path(args[args.index("-o") + 1])
    ir = output.with_suffix(".ll")
    front = [a for a in args if a != "-c"]
    front[front.index("-o") + 1] = str(ir)
    inlining = ["-O1", "-finline-hint-functions", "-Xclang", "-disable-llvm-passes"]
    status = subprocess.call([compiler, "-gline-tables-only", *front, *inlining, "-S", "-emit-llvm"])
    if status:
        return status
    ir.write_text(inline_as_original(with_replay_calls(ir.read_text())))
    target = [args[args.index("-arch") : args.index("-arch") + 2]] if "-arch" in args else [[]]
    status = subprocess.call([compiler, *target[0], "-w", "-O0", "-S", "-emit-llvm", ir, "-o", ir])
    if status:
        return status
    ir.write_text(as_original(ir.read_text()))
    status = subprocess.call([compiler, *code_options(args), "-Wno-unused-command-line-argument", "-c", ir, "-o", output])
    if not status:
        ir.unlink()
    return status


if __name__ == "__main__":
    sys.exit(main())
