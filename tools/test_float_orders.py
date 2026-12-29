"""Tests for the parts of float_orders.py, with small pieces of IR and machine code. They need no game or build."""
import json
from pathlib import Path
import tempfile
import unittest

import capstone

from float_orders_lib.alignment import align, similarity, unmistakable
from float_orders_lib.constants import original_divisor, original_factor, original_value, place_constants, place_factors
from float_orders_lib.executable import Executable, Symbol
from float_orders_lib.expressions import Node, Operand, chains, leaf, normalized
from float_orders_lib.factors import constant_products, literal, merge_factors
from float_orders_lib.inlining import inline_functions, static_functions
from float_orders_lib.ir_reader import FUNCTION, FunctionReader, SourceChain, SourceSine, Unit
from float_orders_lib.ir_types import Types
from float_orders_lib.matching import (
    AMBIGUOUS, CALLED, DIFFERS, LEAST_SCORE, NO_CHAIN, SAME, SIMPLE, Expression, Placement, pair_operands,
    place_function,
)
from float_orders_lib.names import original_name, original_object, source_name, source_object
from float_orders_lib.original import OriginalCall
from float_orders_lib.overloads import signature
from float_orders_lib.parts import Operation, parts
from float_orders_lib.places import inlined_copies, own_key, place_key, source_file
from float_orders_lib.sines import OriginalUse, pair_sines
from float_orders_lib.table import order_tables, write_table
from float_orders_lib.units import ir_command, unit_commands
from float_orders_lib.x86_reader import FunctionReader as MachineReader
from float_orders_lib.x86_reader import OriginalChain


class OrderTest(unittest.TestCase):
    def test_the_sides_of_an_operation_do_not_matter(self):
        self.assertEqual(normalized(((2, 1), 0)), ((1, 2), 0))
        self.assertEqual(normalized((0, (1, 2))), ((1, 2), 0))


class ChainTest(unittest.TestCase):
    def test_sum_with_signs(self):
        a, b, c = map(leaf, ("m+0", "m+4", "m+8"))
        (chain,) = chains([Node("-", a, Node("-", b, c))])
        self.assertEqual((chain.kind, chain.operands, chain.signs), ("S", ["m+0", "m+4", "m+8"], [1, -1, 1]))
        self.assertEqual(chain.node.signature(), "S(+m+0 -m+4 +m+8)")

    def test_a_value_that_is_used_twice_is_one_operand(self):
        part = Node("+", leaf("m+0"), leaf("m+4"))
        found = chains([Node("+", part, leaf("m+8")), Node("*", part, leaf("c2"))])
        self.assertEqual(found, [])

    def test_a_product_has_no_signs(self):
        product = Node("*", Node("negation", Node("*", leaf("m+0"), leaf("c1"))), leaf("m+4"))
        (chain,) = chains([product])
        self.assertEqual(chain.operands, ["m+0", "c1", "m+4"])
        self.assertEqual(product.signature(), "P(m+0 m+4)")


class NameTest(unittest.TestCase):
    def test_functions_have_the_same_name_on_both_sides(self):
        for original, source, name in (
            ("?Update@GCamera@@QAEXXZ", "_ZN7GCamera6UpdateEv", "GCamera::Update"),
            ("??0LHPoint@@QAE@MMM@Z", "_ZN7LHPointC2Efff", "LHPoint::C"),
            ("??1GCamera@@UAE@XZ", "_ZN7GCameraD1Ev", "GCamera::D"),
            ("??GLHPoint@@QBE?AU0@ABU0@@Z", "_ZNK7LHPointmiERKS_", "LHPoint::opG"),
            ("?ArcTan@@YAMMM@Z", "_Z6ArcTanff", "ArcTan"),
            ("_Atan2Positive", "Atan2Positive", "Atan2Positive"),
        ):
            self.assertEqual(original_name(original), name)
            self.assertEqual(source_name(source), name)

    def test_overloads_have_the_same_signature_on_both_sides(self):
        for original, source in {
            "public: void __fastcall LHMatrix::TransformVector(struct LHPoint &, struct LHPoint const &) const":
                "LHMatrix::TransformVector(LHPoint&, LHPoint const&) const",
            "public: static unsigned int __cdecl Hug<1>::Move(class MobileWallHug *, bool (__cdecl *)(int))":
                "Hug<true>::Move(MobileWallHug*, bool (*)(int))",
            "public: struct LHPoint __thiscall Slider<unsigned long, float>::Get(void)":
                "Slider<unsigned long, float>::Get()",
        }.items():
            self.assertEqual(signature(original), signature(source))
        self.assertNotEqual(signature("LHMatrix::TransformVector(LHPoint&) const"),
                            signature("LHMatrix::TransformVector(LHPoint&, LHPoint const&) const"))

    def test_template_arguments_are_left_out(self):
        self.assertEqual(source_name("_ZN8GJVectorI7LHPointE3AddERKS0_"), "GJVector::Add")
        self.assertEqual(source_name("_Z19DrawHandGlowOnWater7LHPointm"), "DrawHandGlowOnWater")
        self.assertEqual(source_name("_ZN3HugILb1EE4MoveEP3Hug"), "Hug::Move")

    def test_objects(self):
        self.assertEqual(original_object("?g_camera@@3PAVGCamera@@A"), "g_camera")
        self.assertEqual(source_object("@_ZN8LH3DTech8g_cameraE"), "g_camera")
        self.assertEqual(source_object("@_ZZ6UpdatevE5count"), "count")
        self.assertEqual(source_object("@g_camera"), "g_camera")


class PlaceTest(unittest.TestCase):
    inline = ("Lionhead/LHPoint.h", 20, 5)
    call = ("Black/Camera.cpp", 100, 9)

    def test_file_does_not_depend_on_the_checkout(self):
        self.assertEqual(source_file("work/native/src/Black/Camera.cpp"), "Black/Camera.cpp")
        self.assertEqual(source_file("src/GameSpy/src/GameSpy/md5c.c"), "GameSpy/md5c.c")

    def test_key_has_every_operation_once_and_in_order(self):
        key = place_key({(self.inline, self.call), (self.call,)})
        self.assertEqual(key, "Black/Camera.cpp:100:9 Lionhead/LHPoint.h:20:5<Black/Camera.cpp:100:9")

    def test_standard_library_is_left_out(self):
        self.assertEqual(own_key({(("/usr/include/c++/v1/math.h", 1, 1), self.call)}), "Black/Camera.cpp:100:9")

    def test_keys_inside_inlined_functions(self):
        copy = frozenset({(self.call,)})
        self.assertEqual(inlined_copies({(self.inline, self.call)}), {copy: "Lionhead/LHPoint.h:20:5"})
        self.assertEqual(inlined_copies({(self.inline, self.call), (self.call,)}), {})
        self.assertEqual(inlined_copies({()}), {})


class MatchingTest(unittest.TestCase):
    places = frozenset({(("Black/Camera.cpp", 1, 1),)})

    def place(self, operands, order, original, kind="S"):
        chain = SourceChain(kind, operands, [1] * len(operands), order, self.places)
        originals = [OriginalChain(kind, original[0], [1] * len(original[0]), original[1], 0x401000)]
        (placement,) = place_function("f", [Expression(chain, {})], [originals])
        return placement.status, placement.order

    def test_similarity(self):
        self.assertEqual(similarity("m+4", "m+4"), 1)
        self.assertEqual(similarity("m*+4", "m+4"), 1)
        self.assertGreater(similarity("P(c2 m+4)", "P(c2 m+8)"), similarity("P(c2 m+4)", "u"))
        self.assertEqual(similarity("m+4", "m+8"), 0)
        self.assertGreater(similarity("atan2(a4,m+4)", "atan2(s@8,m+4)"), similarity("atan2(a4,m+4)", "acos(m+4)"))

    def test_operands_are_paired_by_what_they_are(self):
        score, pairings = pair_operands(["m+4", "c2", "g:TimeStep+0"], ["g:TimeStep+0", "m+4", "c2"])
        self.assertEqual((score, pairings), (1, [(1, 2, 0)]))

    def test_local_variables_are_paired_by_their_distance(self):
        _, pairings = pair_operands(["s@0", "s@4", "s@8"], ["s@7f18", "s@7f10", "s@7f14"])
        self.assertEqual(pairings, [(1, 2, 0)])

    def test_one_place_says_nothing(self):
        """The distance of a single number fits anything. Two of a variable have to be moved together."""
        _, pairings = pair_operands(["s@0", "s@40"], ["s@7f18", "s@7f80"])
        self.assertEqual(pairings, [(0, 1), (1, 0)])

    def test_members_are_paired_with_members(self):
        """MSVC may have a pointer to the middle of the object, so the offsets need not be the same."""
        self.assertEqual(pair_operands(["m+10", "a4", "c2"], ["a8", "c2", "m+3c"])[1], [(2, 0, 1)])

    def test_members_that_were_all_moved(self):
        """MSVC goes through an array of vectors with a pointer to z."""
        score, pairings = pair_operands(["m*+8", "m*+4", "m*+0"], ["m+0", "m+fffffffc", "m+fffffff8"])
        self.assertEqual(pairings, [(0, 1, 2)])
        self.assertLess(LEAST_SCORE, score)
        # Together two sums like this one count less than one with the same offsets.
        self.assertLess(2 * (score - LEAST_SCORE), 1 - LEAST_SCORE)

    def test_moves_that_fit_as_many_members(self):
        """x is still found with an index. The distances of the local variables tell y from z."""
        source = ["P(m*+18 s@10)", "P(m*+1c s@1c)", "P(m*+14 s@4)"]
        self.assertEqual(pair_operands(source, ["P(m+8 s@7f80)", "P(m+4 s@7f74)", "P(m*+14 s@7f68)"])[1], [(1, 0, 2)])

    def test_sum_that_the_original_reads_from_memory(self):
        """MSVC knows a sum it has stored only by its place there."""
        source = [Operand("S(+a0 -a4)", "m+8"), Operand("S(+a0 +a4)", "m+c"), Operand("c2", "c2")]
        self.assertEqual(pair_operands(source, ["m+c", "c2", "m+8"])[1], [(2, 0, 1)])

    def test_sums_that_look_the_same_are_told_apart_by_where_they_are(self):
        # The length of a vector that was multiplied by a matrix. One side knows some of the matrix's numbers.
        source = [Operand("S(+a4 +a8)", "m+10"), Operand("S(+a4 +a8)", "m+14"), Operand("S(+a4 +a8)", "m+18")]
        original = [Operand("S(+s@4 +s@8)", "m+4"), Operand("S(+s@4 +s@8)", "m+0"), Operand("S(+s@4 +s@8)", "m+fffffffc")]
        self.assertEqual(pair_operands(source, original)[1], [(2, 1, 0)])

    def test_operands_that_look_the_same_are_told_apart_by_which_was_there_first(self):
        """The compilers do not move a call or what depends on the way past a call."""
        source = [Operand("u", "u", moment=3), Operand("u", "u", moment=1), "a0"]
        original = [Operand("u", "u", moment=5), Operand("u", "u", moment=8), "a0"]
        self.assertEqual(pair_operands(source, original)[1], [(1, 0, 2)])
        original[0] = Operand("u", "u")  # it is not known when that was there
        self.assertEqual(len(pair_operands(source, original)[1]), 2)

    def test_more_operands_than_can_be_permuted(self):
        names = [f"m+{offset:x}" for offset in range(0, 36, 4)]
        _, pairings = pair_operands(names, names[::-1])
        self.assertEqual(pairings, [tuple(reversed(range(9)))])

    def test_own_signs_tell_operands_apart(self):
        """In a * y0 + b * y1, where a = (x1 - x) / d and b = (x - x0) / d."""
        low, high, x = leaf("m+0"), leaf("m+c"), leaf("a0")
        a, b = (Operand.of(Node("*", Node("-", *sides), leaf("m+4"))) for sides in ((high, x), (x, low)))
        c, d = (Operand.of(Node("*", Node("-", *sides), leaf("m+4"))) for sides in ((low, x), (x, low)))
        self.assertEqual((a.sign, b.sign), (-1, 1))
        self.assertEqual((c, c.sign), (d, -d.sign))
        self.assertEqual(pair_operands([c, d, "c1"], ["c1", d, c])[1], [(2, 1, 0)])

    def test_a_product_of_differences_has_the_sign_of_both(self):
        x, y = leaf("a0"), leaf("a4")
        difference, negative = Node("-", y, x), Node("-", x, y)
        self.assertEqual(Operand.of(Node("*", difference, negative)).sign, -1)
        self.assertEqual(Operand.of(Node("*", difference, Node("-", y, x))).sign, 1)
        self.assertEqual(Operand.of(Node("cos", difference)).sign, 1)

    def test_order_of_the_original(self):
        operands = ["m+0", "m+4", "m+8"]
        self.assertEqual(self.place(operands, ((0, 1), 2), (operands, ((0, 1), 2))), (SAME, normalized(((0, 1), 2))))
        self.assertEqual(self.place(operands, ((0, 1), 2), (operands, (0, (2, 1)))), (DIFFERS, normalized((0, (1, 2)))))
        self.assertEqual(self.place(operands, ((0, 1), 2), (["m+20", "c2", "g:TimeStep+0"], (0, (1, 2)))), (NO_CHAIN, None))

    def test_part_of_an_inlined_function_is_not_in_a_call(self):
        copy = {"copy": {"Zoomer::Update"}}
        first, second = ["m+0", "m+4", "m+8"], ["m+10", "m+14", "m+18"]
        chains = [SourceChain("S", operands, [1] * 3, ((0, 1), 2), self.places) for operands in (first, second)]
        expressions = [Expression(chain, copy) for chain in chains]
        call = OriginalCall(0x401020, "Zoomer::Update")
        inline = [OriginalChain("S", operands, [1] * 3, (0, (1, 2)), 0x401000) for operands in (first, second)]
        self.assertEqual({p.status for p in place_function("f", expressions, [[call, call]])}, {CALLED})
        self.assertEqual({p.status for p in place_function("f", expressions, [[*inline, call]])}, {DIFFERS})

    def test_operands_that_cannot_be_told_apart(self):
        status, _ = self.place(["u", "u", "c2"], ((0, 1), 2), (["u", "u", "c2"], ((0, 2), 1)))
        self.assertEqual(status, AMBIGUOUS)

    def test_ones_of_a_product_come_last(self):
        status, order = self.place(["c1", "m+4", "m+8"], ((0, 1), 2), (["m+0", "m+0", "m+0"], ((0, 1), 2)), "P")
        self.assertEqual((status, order), (SIMPLE, normalized(((1, 2), 0))))

    def test_alignment_keeps_the_order(self):
        scores = [[0, 1, 0], [1, 0, 0], [0, 0, 1]]
        total, pairs = align(scores, range(3), range(3), least=0.4, cost=0.4)
        self.assertAlmostEqual(total, 1.2)
        self.assertEqual(len(pairs), 2)
        self.assertEqual(pairs[2], 2)


class SineTest(unittest.TestCase):
    place = (("Black/PSysModifiers.cpp", 347, 23),)

    def test_a_sine_that_msvc_computes_earlier(self):
        yaw, pitch = "cos(atan2(m+8,m+0))", "cos(u)"
        self.assertEqual(unmistakable([yaw, pitch, pitch], [pitch, yaw]), {0: 1})
        sines = [SourceSine("cos", signature, self.place) for signature in (yaw, pitch, pitch)]
        originals = [OriginalUse(address, "cos", signature, "used") for address, signature in enumerate((pitch, yaw))]
        _, pairs = pair_sines(sines, [set()] * 3, originals)
        self.assertEqual(pairs, {0: 1, 1: 0})

    def test_call_of_a_function_that_the_sources_have_inline(self):
        sines = [SourceSine("sin", "sin(m+4)", None), SourceSine("sin", "sin(m+8)", None)]
        originals = [OriginalCall(0x10, "Turn"), OriginalUse(0x20, "sin", "sin(m+8)", "used")]
        self.assertEqual(pair_sines(sines, [{"Turn"}, set()], originals)[1], {0: 0, 1: 1})


class PartsTest(unittest.TestCase):
    """float height = a * b * c; return height * d;"""

    product, last = (("A.cpp", 1, 17),), (("A.cpp", 2, 15),)
    first = Operation(0, 1, (("A.cpp", 1, 21),))
    sites = Operation(Operation(first, 2, product), 3, last)

    def test_statements_of_an_expression(self):
        found = dict(parts(self.sites, ((0, (1, 2)), 3)))
        self.assertEqual(found, {frozenset([self.product, self.first.place]): (0, (1, 2))})

    def test_what_the_original_mixed_has_no_parts(self):
        self.assertEqual(list(parts(self.sites, (((0, 3), 1), 2))), [])

    def test_variable_is_an_operand_of_the_last_statement(self):
        """float height = a * b; return height * c * d;"""
        place = (("A.cpp", 2, 11),)
        sites = Operation(Operation(self.first, 2, place), 3, last := self.last)
        self.assertEqual(dict(parts(sites, (((0, 1), 3), 2))), {frozenset([place, last]): ((0, 2), 1)})

    def test_operations_of_one_line_belong_together(self):
        line = Operation(Operation(Operation(0, 1, (("A.cpp", 2, 5),)), 2, (("A.cpp", 2, 9),)), 3, self.last)
        self.assertEqual(list(parts(line, (((0, 1), 2), 3))), [])


class TableTest(unittest.TestCase):
    inline = ("Lionhead/LHPoint.h", 20, 5)
    call = ("Black/Camera.cpp", 100, 9)

    def test_expressions_of_a_macro_are_numbered(self):
        places = frozenset({(self.call,)})
        orders = ((0, 1), 2), None, (0, (1, 2))
        placements = [Placement("f", places, SAME if order else NO_CHAIN, order) for order in orders]
        functions, _ = order_tables(placements)
        key = "Black/Camera.cpp:100:9"
        self.assertEqual(functions, {"f": {key: orders[0], f"{key} #1": None, f"{key} #2": orders[2]}})

    def test_part_is_an_expression_of_the_function(self):
        sites, order = PartsTest.sites, ((0, (1, 2)), 3)
        functions, _ = order_tables([Placement("f", frozenset({(self.call,)}), NO_CHAIN),
                                     Placement("f", frozenset([sites.place, sites.left.place]), SAME, order, sites)])
        self.assertEqual(functions["f"]["A.cpp:1:17 A.cpp:1:21"], (0, (1, 2)))

    def test_inlined_expression_is_known_by_itself(self):
        inlined = frozenset({(self.inline, self.call)})
        _, expressions = order_tables([Placement("f", inlined, DIFFERS, ((0, 1), 2))])
        self.assertEqual(expressions["Lionhead/LHPoint.h:20:5"], ((0, 1), 2))
        own = Placement("LHPoint::Length", frozenset({(self.inline,)}), SAME, (0, (1, 2)))
        _, expressions = order_tables([Placement("f", inlined, DIFFERS, ((0, 1), 2)), own])
        self.assertEqual(expressions["Lionhead/LHPoint.h:20:5"], (0, (1, 2)))

    def test_file(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "table.json"
            write_table(path, [], {"f": {"a:1:1": "used"}, "g": {"a:1:1": "stored"}}, ["f"], {}, ["h"], {"a:1:1": [0.5]})
            table = json.loads(path.read_text())
        self.assertEqual(table["sine_places"], {"a:1:1": "stored"})
        self.assertEqual(table["returns"], ["f"])
        self.assertEqual(table["inlined"], ["h"])
        self.assertEqual(table["factors"], {"a:1:1": [0.5]})


class InliningTest(unittest.TestCase):
    ir = """
define internal void @_ZL5Placef(float noundef %0) #1 !dbg !5 {
  ret void
}
define internal void @_ZL5Applyf(float noundef %0) #1 !dbg !6 {
  ret void
}
define void @_Z6Updatev() #1 {
  ret void
}
attributes #1 = { noinline "a"="b" }
"""

    def test_static_function_that_the_original_does_not_have(self):
        self.assertEqual(static_functions(self.ir), ["_ZL5Placef", "_ZL5Applyf"])
        ir = inline_functions(self.ir, ["_ZL5Placef", "_Z6Updatev"])
        self.assertEqual(static_functions(ir), ["_ZL5Applyf"])
        self.assertIn("@_ZL5Placef(float noundef %0) #100001 !dbg !5 {", ir)
        self.assertIn('attributes #100001 = { alwaysinline "a"="b" }', ir)
        self.assertIn("@_Z6Updatev() #1 {", ir)


class ConstantTest(unittest.TestCase):
    exact = 2.35619455575943  # 135.0f * PI_F / 180.0f with doubles, and with floats:
    rounded = 2.356194496154785
    place = (("Black/A.cpp", 1, 2),)

    def test_value_of_the_original(self):
        self.assertEqual(original_value(-self.rounded, {self.exact, 2.4}), -self.exact)
        self.assertEqual(original_value(self.rounded, {self.exact, self.rounded}), self.rounded)
        self.assertIsNone(original_value(2.3, {self.exact}))

    def test_only_what_differs_everywhere_is_in_the_table(self):
        constant = self.place, self.rounded, False
        unit = [("f", {constant, (self.place, 4.0, False)}), ("g", {constant})]
        originals = {"f": {self.exact, 4.0}}
        self.assertEqual(place_constants([unit], originals), {"Black/A.cpp:1:2": {repr(self.rounded): self.exact}})
        self.assertEqual(place_constants([unit], originals | {"g": {self.rounded}}), {})

    def test_divisor(self):
        self.assertAlmostEqual(original_divisor(-self.rounded, {1 / self.exact}), -self.exact, 14)
        self.assertEqual(original_divisor(self.rounded, {1 / self.exact, 1 / self.rounded}), self.rounded)
        self.assertEqual(original_divisor(self.rounded, {1 / self.exact, self.rounded}), self.rounded)
        self.assertIsNone(original_divisor(self.rounded, {4.0}))


class FactorTest(unittest.TestCase):
    place = (("Black/Star.cpp", 1, 2),)
    lines = [
        "  %2 = fmul float %1, 5.000000e-01, !dbg !7",
        "  %3 = fdiv float %2, 4.000000e+00, !dbg !8",
        "  ret float %3",
    ]

    def test_factors_that_follow_one_another(self):
        (product,) = constant_products(self.lines)
        self.assertEqual([(step.line, step.factor) for step in product], [(0, 0.5), (1, 0.25)])
        self.assertEqual(list(constant_products([*self.lines, "  ret float %2"])), [])

    def test_merged_factor(self):
        self.assertEqual(
            merge_factors(self.lines, lambda debug, factors: 0.125),
            [f"  %3 = fmul float %1, {literal(0.125)}, !dbg !8", "  ret float %3"],
        )
        self.assertEqual(merge_factors(self.lines, lambda debug, factors: None), self.lines)

    def test_merged_factor_that_is_no_float(self):
        lines = merge_factors(self.lines, lambda debug, factors: 0.1)
        self.assertEqual(lines[1], f'  %"3.exact" = fmul double %"3.operand", {literal(0.1)}, !dbg !8')

    def test_factor_of_the_original(self):
        self.assertEqual(original_factor([0.5, 0.25], {0.125}), 0.125)
        self.assertEqual(original_factor([-0.5, 0.25], {0.125}), -0.125)
        self.assertIsNone(original_factor([0.5, 0.25], {0.5, 0.25, 0.125}))
        self.assertIsNone(original_factor([0.5, 0.25], {0.5}))

    def test_functions_have_to_agree(self):
        self.assertEqual(place_factors([[(self.place, 0.125, 0.125)]]), {"Black/Star.cpp:1:2": [0.125]})
        self.assertEqual(place_factors([[(self.place, 0.125, 0.125), (self.place, 0.125, None)]]), {})


class UnitTest(unittest.TestCase):
    def test_only_units_of_the_game_are_compiled(self):
        with tempfile.TemporaryDirectory() as folder:
            build, sources = Path(folder), Path("/decomp/src")
            files = "/decomp/src/Black/Camera.cpp", "/project/compat/src/crt.cpp"
            commands = [{"command": f"c++ -arch arm64 -DA=1 -MD -MT x -MF x.d -o x.o -c {file}"} for file in files]
            (build / "compile_commands.json").write_text(json.dumps(commands))
            units = unit_commands(build, sources)
        self.assertEqual(list(units), ["Black_Camera.cpp"])
        command = ir_command(units["Black_Camera.cpp"], "out.ll")
        self.assertEqual(command[-2:], ["-o", "out.ll"])
        for option in ("-arch", "arm64", "-MD", "-MF", "x.o"):
            self.assertNotIn(option, command)
        self.assertIn("-DA=1", command)

    def test_offsets_in_structures(self):
        types = Types('%struct.P = type { i8, double, [4 x %struct.Q] }\n%struct.Q = type { float, float }\n')
        self.assertEqual(types.offset("%struct.P", ["i32 0", "i32 2", "i32 3", "i32 1"]), (44, False))
        self.assertEqual(types.offset("%struct.P", ["i32 1", "i32 2", "i32 %5"]), (64, True))


class Code(Executable):
    """An executable with one function."""

    def __init__(self, code):
        self.base = 0x401000
        self.image = code
        self.functions = {self.base: Symbol(self.base, "f", len(code))}
        self.objects = []
        self.decoder = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        self.decoder.detail = True


class ReaderTest(unittest.TestCase):
    """Both sides of float f(float x, float y, float *z) { return x + y + *z; }"""

    def test_source(self):
        ir = """
define float @f(float noundef %0, float noundef %1, ptr noundef %2) #0 !dbg !5 {
  %4 = load float, ptr %2, align 4, !dbg !8
  %5 = fadd float %0, %1, !dbg !9
  %6 = fadd float %5, %4, !dbg !8
  ret float %6, !dbg !8
}
!1 = !DIFile(filename: "work/src/Black/Camera.cpp", directory: "/project")
!5 = distinct !DISubprogram(name: "f", scope: !1, file: !1, line: 1)
!8 = !DILocation(line: 2, column: 18, scope: !5)
!9 = !DILocation(line: 2, column: 14, scope: !5)
"""
        (chain,) = FunctionReader(Unit(ir, set()), FUNCTION.search(ir)).read().chains
        self.assertEqual(chain[:4], ("S", ["a0", "a4", "m+0"], [1, 1, 1], ((0, 1), 2)))
        self.assertEqual(place_key(chain.places), "Black/Camera.cpp:2:14 Black/Camera.cpp:2:18")

    def test_object_that_is_passed_by_value(self):
        """float f(Point p, float x) { return p.x + p.y + x; }"""
        ir = """
define float @f(ptr noundef %0, float noundef %1) #0 !dbg !5 {
    #dbg_value(ptr %0, !10, !DIExpression(DW_OP_deref), !8)
  %3 = load float, ptr %0, align 4, !dbg !8
  %4 = getelementptr inbounds nuw i8, ptr %0, i32 4, !dbg !8
  %5 = load float, ptr %4, align 4, !dbg !8
  %6 = fadd float %3, %5, !dbg !9
  %7 = fadd float %6, %1, !dbg !8
  ret float %7, !dbg !8
}
!1 = !DIFile(filename: "work/src/Black/Camera.cpp", directory: "/project")
!5 = distinct !DISubprogram(name: "f", scope: !1, file: !1, line: 1)
!8 = !DILocation(line: 2, column: 18, scope: !5)
!9 = !DILocation(line: 2, column: 14, scope: !5)
!10 = !DILocalVariable(name: "p", arg: 1, scope: !5, file: !1, line: 1, type: !11)
!11 = !DIDerivedType(tag: DW_TAG_const_type, baseType: !12)
!12 = distinct !DICompositeType(tag: DW_TAG_structure_type, name: "Point", file: !1, line: 1, size: 96)
"""
        (chain,) = FunctionReader(Unit(ir, set()), FUNCTION.search(ir)).read().chains
        self.assertEqual(chain.operands, ["a0", "a4", "ac"])
        pointer = ir.replace("DW_OP_deref", "")
        (chain,) = FunctionReader(Unit(pointer, set()), FUNCTION.search(pointer)).read().chains
        self.assertEqual(chain.operands, ["m+0", "m+4", "a4"])

    def test_original(self):
        code = bytes.fromhex(
            "8b44240c"  # mov eax, [esp + 12]
            "d900"  # fld [eax]
            "d8442408"  # fadd [esp + 8]
            "d8442404"  # fadd [esp + 4]
            "c3"  # ret
        )
        (chain,), sines = MachineReader(Code(code), 0x401000, frozenset()).read()
        self.assertEqual(chain, ("S", ["m+0", "a4", "a0"], [1, 1, 1], ((0, 1), 2), 0x40100A))
        self.assertEqual(sines, [])

    def test_operands_that_look_the_same_keep_their_numbers(self):
        loads = "8b442404" "8b4c2408" "8b54240c"  # mov eax, [esp + 4]; mov ecx, [esp + 8]; mov edx, [esp + 12]
        (chain,), _ = self.read_original(loads + "d900" "d901" "d802" "dec1" "c3")  # [eax] + ([ecx] + [edx])
        self.assertEqual((chain.operands, chain.order), (["m+0"] * 3, ((1, 2), 0)))
        (chain,), _ = self.read_original(loads + "d900" "d801" "d802" "c3")  # ([eax] + [ecx]) + [edx]
        self.assertEqual((chain.operands, chain.order), (["m+0"] * 3, ((0, 1), 2)))

    def test_element_of_a_global_array(self):
        code = Code(bytes.fromhex("8b442404" "d98004104000" "d88008104000" "d8442408" "c3"))
        code.objects = [Symbol(0x401004, "?table@@3PAMA", 8)]  # the code adds up table[x], table[x + 1], y
        (chain,), _ = MachineReader(code, 0x401000, frozenset()).read()
        self.assertEqual(chain.operands, ["g:table+0*", "g:table+4*", "a4"])

    def read_original(self, code):
        return MachineReader(Code(bytes.fromhex(code)), 0x401000, frozenset()).read()

    def test_conversion_of_a_sine_is_not_another_one(self):
        ir = """
define float @f(double noundef %0) #0 !dbg !5 {
  %2 = call double @cos(double noundef %0), !dbg !8
  %3 = fptrunc double %2 to float, !dbg !8
  ret float %3, !dbg !8
}
!1 = !DIFile(filename: "work/src/Black/Camera.cpp", directory: "/project")
!5 = distinct !DISubprogram(name: "f", scope: !1, file: !1, line: 1)
!8 = !DILocation(line: 2, column: 18, scope: !5)
"""
        sines = FunctionReader(Unit(ir, set()), FUNCTION.search(ir)).read().sines
        self.assertEqual([sine.signature for sine in sines], ["cos(a0)"])

    def test_local_variable_from_ebp_or_esp(self):
        chains, _ = self.read_original(
            "558bec"  # push ebp; mov ebp, esp
            "83ec08"  # sub esp, 8
            "d94508"  # fld [ebp + 8]
            "d95dfc"  # fstp [ebp - 4]
            "d9442404"  # fld [esp + 4]
            "d8450c"  # fadd [ebp + 12]
            "d84510"  # fadd [ebp + 16]
            "8be55dc3"  # mov esp, ebp; pop ebp; ret
        )
        self.assertEqual([chain.operands for chain in chains], [["a0", "a4", "a8"]])

    def test_result_of_a_call_on_one_way(self):
        chains, _ = self.read_original(
            "85c07405"  # test eax, eax; je to the fld
            "ff5004eb04"  # call [eax + 4]; jmp to the fadd
            "d9442404"  # fld [esp + 4]
            "d8442408"  # fadd [esp + 8]
            "d844240c"  # fadd [esp + 12]
            "c3"
        )
        self.assertEqual([chain.operands for chain in chains], [["u", "a4", "a8"]])

    def test_which_operand_was_there_first(self):
        code = Code(bytes.fromhex(
            "56578bf1"  # push esi; push edi; mov esi, ecx
            "e80d000000"  # call g
            "e808000000"  # call g
            "dec1"  # faddp st(1)
            "d84608"  # fadd [esi + 8]
            "5f5ec3"  # pop edi; pop esi; ret
            "c3"  # g
        ))
        code.functions[0x401016] = Symbol(0x401016, "g", 1)
        operands = self.read_operands(code, returning={"g"})
        moments = [operand.moment for operand in operands if operand == "call"]
        self.assertEqual((len(moments), len(set(moments))), (2, 2))
        # Nobody knows whether a virtual function returns a number. The last number must be of the last call.
        virtual = "8b06ff10"  # mov eax, [esi]; call [eax]
        operands = self.read_operands(Code(bytes.fromhex("568bf1" + virtual * 2 + "dec1" "d84608" "5ec3")))
        self.assertEqual([operand.moment is None for operand in operands if operand == "call"], [True, False])

    def read_operands(self, code, returning=frozenset()):
        (chain,), _ = MachineReader(code, 0x401000, returning).read()
        self.assertEqual(sorted(chain.operands), ["call", "call", "m+8"])
        return chain.operands

    def test_tangent_leaves_a_one(self):
        chains, sines = self.read_original(
            "d9442404"  # fld [esp + 4]
            "d9f2ddd8"  # fptan; fstp st(0)
            "d84c2408"  # fmul [esp + 8]
            "c3"
        )
        self.assertEqual((chains, [sine.signature for sine in sines]), ([], ["tan(a0)"]))

    def test_register_that_is_loaded_through_itself(self):
        chains, _ = self.read_original(
            "83ec04"  # sub esp, 4
            "8b442408"  # mov eax, [esp + 8]
            "d944240c"  # fld [esp + 12]
            "d95804"  # fstp [eax + 4]
            "8b4004"  # mov eax, [eax + 4]
            "890424"  # mov [esp], eax
            "d90424"  # fld [esp]
            "d8442410"  # fadd [esp + 16]
            "d8442414"  # fadd [esp + 20]
            "83c404c3"  # add esp, 4; ret
        )
        self.assertEqual([chain.operands for chain in chains], [["a4", "a8", "ac"]])

    def test_negated_sine_is_noted_by_itself(self):
        _, sines = self.read_original(
            "d9442404"  # fld [esp + 4]
            "d9fe"  # fsin
            "d9c0"  # fld st(0)
            "d9e0"  # fchs
            "d919"  # fstp [ecx]
            "d8480c"  # fmul [eax + 0xc]
            "d95904"  # fstp [ecx + 4]
            "c3"
        )
        self.assertEqual(
            [(sine.function, sine.signature, sine.uses) for sine in sines],
            [("sin", "sin(a0)", {"stored", "used"}), ("negated", "sin(a0)", {"stored"})],
        )

    def test_sine_that_one_way_brings(self):
        sine = "d9442404" "d9fe"  # fld [esp + 4]; fsin
        zero = "d9ee"  # fldz
        for ways in ("7408" + sine + "eb02" + zero, "7404" + zero + "eb06" + sine):  # je to the second, jmp to the end
            _, sines = self.read_original(
                "85c0" + ways +  # test eax, eax
                "d8480c"  # fmul [eax + 0xc]
                "d919c3"  # fstp [ecx]; ret
            )
            self.assertEqual([sine.uses for sine in sines], [{"used"}])

    def test_sine_that_one_way_returns(self):
        _, sines = self.read_original(
            "d9442404"  # fld [esp + 4]
            "d9ff"  # fcos
            "85c0"  # test eax, eax
            "7404"  # je to the ret
            "d8442408"  # fadd [esp + 8]
            "c3"
        )
        self.assertEqual([sine.uses for sine in sines], [{"used", "returned"}])


if __name__ == "__main__":
    unittest.main()
