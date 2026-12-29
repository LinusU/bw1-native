import unittest
from unittest import mock

import x87_single as x87
from float_orders_lib.ir_types import Types

TYPES = Types("%struct.Matrix = type { float, float, float, [2 x float] }")

def single(*lines, sine=lambda debug, kind="": None, returning=(), returns_all=False):
    """The body of a function after the step, without the original's orders."""
    function = x87.Function(False, set(), x87.Source(""), sine, returning, returns_all, TYPES)
    return function.rewrite([f"  {line}" for line in lines])


class X87SingleTest(unittest.TestCase):
    def test_double_operation_is_rounded(self):
        self.assertEqual(single("%3 = fadd double %1, %2"), [
            '  %"3.wide" = fadd double %1, %2',
            '  %"3.single" = fptrunc double %"3.wide" to float',
            '  %3 = fpext float %"3.single" to double'])

    def test_float_operation_is_left_alone(self):
        self.assertEqual(single("%3 = fmul float %1, %2"), ["  %3 = fmul float %1, %2"])

    def test_integer_enters_unrounded(self):
        lines = single("%2 = sitofp i32 %1 to float", "%4 = fmul float %2, %3")
        self.assertIn('  %"2.all" = sitofp i32 %1 to double', lines)
        self.assertIn('  %"4.wide" = fmul double %"2.all", %"4.right"', lines)
        self.assertEqual(lines[-1], '  %4 = fptrunc double %"4.wide" to float')

    def test_division_by_a_literal_multiplies(self):
        self.assertEqual(single("%2 = fdiv float %1, 1.000000e+01"),
                         [f"  %2 = fmul float %1, {x87.reciprocal('float', '10.0')}"])
        self.assertIsNone(x87.reciprocal("float", "0.0"))

    def test_reciprocal_is_a_double_for_a_double(self):
        absolute = "%2 = call float @_ZNSt3__16__math4fabsB9nqe220106Ef(float %1)"
        factor = x87.reciprocal("double", "10.0")
        self.assertNotEqual(factor, x87.reciprocal("float", "10.0"))
        self.assertIn(f'  %"4.wide" = fmul double %"4.left", {factor}',
                      single(absolute, "%3 = fmul float %2, %y", "%4 = fdiv float %3, 1.000000e+01"))
        for between in ("%3 = call float @f(float %2)", "%3 = load float, ptr %2"):
            self.assertEqual(single(absolute, between, "%4 = fdiv float %3, 1.000000e+01")[-1],
                             f"  %4 = fmul float %3, {x87.reciprocal('float', '10.0')}")

    def test_call_of_an_inline_function(self):
        source = x87.Source("""
!1 = !DIFile(filename: "Length.h", directory: "/src")
!2 = !DIFile(filename: "c++/v1/__math/roots.h", directory: "/sdk")
!3 = distinct !DISubprogram(name: "GetLength", file: !1)
!4 = distinct !DISubprogram(name: "sqrt", file: !2)
!5 = !DILocation(line: 1, column: 1, scope: !4, inlinedAt: !6)
!6 = distinct !DILocation(line: 2, column: 1, scope: !3, inlinedAt: !7)
!7 = distinct !DILocation(line: 3, column: 1, scope: !3)
!8 = !DILocation(line: 2, column: 5, scope: !3, inlinedAt: !7)
""")
        self.assertEqual(source.call(", !dbg !5"), ("7", True))
        self.assertEqual(source.call(", !dbg !8"), ("7", False))
        self.assertEqual(source.call(", !dbg !7"), (None, False))

    def test_division_by_a_constant_variable_divides(self):
        self.assertTrue(x87.divides_by_variable("/ MaximumSpeed;"))
        self.assertTrue(x87.divides_by_variable("/ (float)MaximumSpeed;"))
        self.assertFalse(x87.divides_by_variable("/ 10.0f * MaximumSpeed;"))
        self.assertFalse(x87.divides_by_variable("/ MAXIMUM_SPEED;"))

    def test_sine_keeps_its_bits_unless_it_was_stored(self):
        call = "%2 = call float @sinf(float %1)"
        product = "%4 = fmul float %2, %3"
        self.assertIn('  %"4.wide" = fmul double %"2.all", %"4.right"', single(call, product))
        self.assertEqual(single(call, product, sine=lambda debug, kind="": "stored")[-1], "  %4 = fmul float %2, %3")

    def test_negated_sine_that_was_stored(self):
        lines = "%2 = call float @sinf(float %1)", "%3 = fneg float %2", "%4 = fmul float %3, %y"
        for kept in ("used", "stored"):
            result = single(*lines, sine=lambda debug, kind="": kept if kind else "used")
            self.assertEqual("  %4 = fmul float %3, %y" in result, kept == "stored")

    def test_absolute_value_keeps_the_bits(self):
        lines = single("%2 = call float @sinf(float %1)", "%3 = call float @llvm.fabs.f32(float %2)", "%4 = fmul float %3, %y")
        self.assertIn('  %"3.all" = call double @llvm.fabs.f64(double %"2.all")', lines)
        self.assertIn('  %"4.wide" = fmul double %"3.all", %"4.right"', lines)

    def test_sine_is_still_there_after_a_store(self):
        def product(*between):
            lines = ["%p = alloca ptr", "%q = alloca [2 x float]", "store ptr %object, ptr %p", "%1 = load ptr, ptr %p",
                     "%2 = call float @sinf(float %x)", "store float %2, ptr %1, align 4", *between, "%3 = load ptr, ptr %p",
                     "%4 = load float, ptr %3, align 4", "%5 = fmul float %4, %y"]
            return single(*lines, sine=lambda debug, kind="": "used")

        self.assertIn('  %"5.wide" = fmul double %"2.all", %"5.right"', product())
        for between in ("store float 0.0, ptr %other, align 4", "call void @f()", "store ptr %other, ptr %p", "store float 0.0, ptr %p, align 4"):
            self.assertEqual(product(between)[-1], "  %5 = fmul float %4, %y", between)
        self.assertIn('  %"5.wide" = fmul double %"2.all", %"5.right"', product("store float 0.0, ptr %q, align 4"))

    def test_unknown_pointer_leaves_a_sine_in_a_variable(self):
        def product(*before):
            lines = ["%m = alloca %struct.Matrix", "%p = alloca ptr", "store ptr %m, ptr %p", *before, "%1 = load ptr, ptr %p",
                     "%2 = call float @sinf(float %x)", "store float %2, ptr %1, align 4", "store float 0.0, ptr %other, align 4",
                     "%3 = load float, ptr %1, align 4", "%4 = fmul float %3, %y"]
            return single(*lines, sine=lambda debug, kind="": "used")

        self.assertIn('  %"4.wide" = fmul double %"2.all", %"4.right"', product())
        for before in "call void @keep(ptr %m)", "store ptr %m, ptr @kept":
            self.assertEqual(product(before)[-1], "  %4 = fmul float %3, %y", before)

    def test_sine_on_one_side_of_a_conditional_operator(self):
        def product(other):
            return single("%2 = call float @sinf(float %1)", f"%4 = phi float [ %2, %a ], [ {other}, %b ], !dbg !1",
                          "%5 = fmul float %4, %y", sine=lambda debug, kind="": "used")

        self.assertIn('  %"4.all" = phi double [ %"2.all", %a ], [ 0.000000e+00, %b ]', product("0.000000e+00"))
        self.assertIn('  %"5.wide" = fmul double %"4.all", %"5.right"', product("0.000000e+00"))
        self.assertEqual(product("%3")[-1], "  %5 = fmul float %4, %y")

    def test_other_members_leave_a_sine_there(self):
        def product(stored, *between):
            lines = ["%m = alloca %struct.Matrix", "%1 = getelementptr %struct.Matrix, ptr %p, i32 0, i32 2",
                     "%2 = call float @sinf(float %x)", "store float %2, ptr %1, align 4",
                     f"%3 = getelementptr {stored}", "store float 0.0, ptr %3, align 4", *between,
                     "%4 = getelementptr [5 x float], ptr %p, i64 0, i64 2", "%5 = load float, ptr %4, align 4",
                     "%6 = fmul float %5, %y"]
            return single(*lines, sine=lambda debug, kind="": "used")

        wide = '  %"6.wide" = fmul double %"2.all", %"6.right"'
        for stored in ("%struct.Matrix, ptr %p, i32 0, i32 1", "[5 x float], ptr %p, i64 0, i64 3", "float, ptr %m, i64 1"):
            self.assertIn(wide, product(stored), stored)
        for stored in ("[5 x float], ptr %p, i64 0, i64 2", "[5 x float], ptr %p, i64 0, i64 %i", "float, ptr %other, i64 1"):
            self.assertEqual(product(stored)[-1], "  %6 = fmul float %5, %y", stored)
        self.assertEqual(product("float, ptr %m, i64 1", "store ptr %m, ptr %q")[-1], "  %6 = fmul float %5, %y")

    def test_result_returned_in_the_fpu(self):
        returned = single("%2 = call float @cosf(float %1)", "ret float %2", returns_all=True)
        self.assertIn(f'  store double %"2.all", ptr {x87.RESULT}', returned)
        used = single("%2 = call float @angle(float %1)", "%4 = fadd float %2, %3", returning={"angle"})
        self.assertIn(f'  %"2.all" = load double, ptr {x87.RESULT}', used)

    def test_constant_of_the_original(self):
        constants, used = {0.02: 0.019999999552965164, 0.5: 0.25, 1.0: 1.1}, set()
        exact = x87.literal(1.1)
        self.assertEqual(x87.with_constants("  store double 2.000000e-02, ptr %1", constants, used),
                         [f"  store double {x87.literal(0.019999999552965164)}, ptr %1"])
        self.assertEqual(x87.with_constants("  store float 1.000000e+00, ptr %1", constants, used),
                         [f"  store float {x87.literal(x87.as_float(1.1))}, ptr %1"])
        self.assertEqual(x87.with_constants("  %2 = fmul float %1, 1.000000e+00, !dbg !7", constants, used), [
            '  %"2.operand0" = fpext float %1 to double, !dbg !7',
            f'  %"2.exact" = fmul double %"2.operand0", {exact}, !dbg !7',
            '  %2 = fptrunc double %"2.exact" to float, !dbg !7'])
        self.assertEqual(x87.with_constants("  %2 = fcmp ogt float %1, 1.000000e+00", constants, used)[-1],
                         f'  %2 = fcmp ogt double %"2.operand0", {exact}')
        self.assertIn(f'  %"2.exact" = call double @cos(double {exact})',
                      x87.with_constants("  %2 = call float @cosf(float noundef 1.000000e+00)", constants, used))
        self.assertEqual(used, {("cos", 1)})
        other = "  %2 = fmul float %1, 3.000000e+00"
        self.assertEqual(x87.with_constants(other, constants, used), [other])

    def test_length_of_a_tiny_vector(self):
        squares = "%3 = fmul float %1, %1", "%4 = fmul float %2, %2", "%5 = fadd float %3, %4"
        lines = single(*squares, "%6 = call float @sqrtf(float %5)")
        self.assertIn(f'  %"6.tiny" = fcmp olt double %"6.under", {x87.literal(2.0**-100)}', lines)
        self.assertEqual(lines[-2:], [
            '  %"6.wide" = call double @llvm.sqrt.f64(double %"6.argument")',
            '  %6 = fptrunc double %"6.wide" to float'])
        self.assertEqual(sum(".scaled\" = " in line for line in lines), 3)

    def test_length_that_was_in_a_variable(self):
        lines = single("%p = alloca float", "%2 = fmul float %1, %1", "store float %2, ptr %p, align 4",
                       "%3 = load float, ptr %p, align 4", "%4 = call float @sqrtf(float %3)")
        self.assertIn('  %"4.tiny" = fcmp olt double %"4.under", ' + x87.literal(2.0**-100), lines)

    def test_length_with_the_order_of_the_original(self):
        lines = single("%2 = fpext float %1 to double", "%3 = fmul double %2, %2", "%4 = fptrunc double %3 to float",
                       "%5 = call float @sqrtf(float %4)")
        self.assertIn('  %"5.tiny" = fcmp olt double %3, ' + x87.literal(2.0**-100), lines)

    def test_reciprocal_of_a_tiny_length(self):
        """float scale = 1.0f / length; *z = scale * x;"""
        lines = single(
            "%scale = alloca float, align 4", "%3 = fdiv float 1.000000e+00, %1", "store float %3, ptr %scale, align 4",
            "%4 = load float, ptr %scale, align 4", "%5 = fmul float %4, %2")
        self.assertIn('  %"3.fits" = and i1 %"3.over", %"3.divides"', lines)
        self.assertIn('  %"3.all" = select i1 %"3.fits", double %"3.large", double %"3.normal"', lines)
        self.assertIn('  %"4.all" = load double, ptr %"scale.all"', lines)
        self.assertEqual(lines[-2:], [
            '  %"5.wide" = fmul double %"4.all", %"5.right"',
            '  %5 = fptrunc double %"5.wide" to float'])

    def test_reciprocal_in_memory_is_a_float(self):
        lines = single(
            "%3 = fdiv float 1.000000e+00, %1", "store float %3, ptr %2, align 4", "%4 = load float, ptr %2, align 4",
            "%5 = fmul float %4, %4")
        self.assertEqual(lines[-1], "  %5 = fmul float %4, %4")

    def test_root_of_something_else(self):
        lines = "%3 = fadd float %1, %2", "%4 = call float @sqrtf(float %3)"
        self.assertEqual(single(*lines), ["  " + line for line in lines])

    def test_factor_that_the_original_has_for_several(self):
        orders = x87.Orders("")
        orders.place = lambda location: ["A.cpp:1:2"]
        orders.factors = {"A.cpp:1:2": [0.125]}
        self.assertEqual(orders.factor(", !dbg !7", [0.5, 0.25]), 0.125)
        self.assertIsNone(orders.factor(", !dbg !7", [0.5, 0.5]))
        self.assertIsNone(orders.factor("", [0.5, 0.25]))

    def test_factor_of_an_inline_function_is_merged_with_those_of_its_caller(self):
        ir = """define float @f(float %x) {
  %height = fmul float %x, 1.500000e+01, !dbg !5
  %speed = fmul float %height, 3.000000e+00, !dbg !6
  ret float %speed
}
!1 = !DIFile(filename: "/src/A.cpp", directory: "")
!2 = !DIFile(filename: "/src/A.h", directory: "")
!3 = distinct !DISubprogram(name: "f", file: !1)
!4 = distinct !DISubprogram(name: "GetHeight", file: !2)
!5 = !DILocation(line: 9, column: 1, scope: !4, inlinedAt: !6)
!6 = !DILocation(line: 1, column: 2, scope: !3)
"""
        with mock.patch.object(x87, "original_table", lambda: {
                "functions": {}, "expressions": {}, "factors": {"A.cpp:1:2": [45.0]}}):
            lines = x87.as_original(ir).split("\n")
        self.assertEqual(lines[1], f"  %speed = fmul float %x, {x87.literal(45.0)}, !dbg !6")

    def test_equal_expressions_of_a_macro_have_the_same_order(self):
        self.assertEqual(x87.numbered({"A.cpp:1:2": [[1, 2], 0]}, "A.cpp:1:2", 1), [[1, 2], 0])
        self.assertIsNone(x87.numbered({"A.cpp:1:2": [[1, 2], 0], "A.cpp:1:2 #1": None}, "A.cpp:1:2", 1))
        self.assertIsNone(x87.numbered({"A.cpp:1:2": [[1, 2], 0], "A.cpp:1:2 #1": None}, "A.cpp:1:2", 2))
        self.assertIsNone(x87.numbered({}, "A.cpp:1:2", 0))

    def test_order_must_have_every_operand(self):
        orders = x87.Orders("")
        orders.functions = {}
        orders.expressions = {"A.h:1:2 A.h:1:4": [[0, 2], 1]}
        places = [["A.h:1:2", "B.cpp:9:1"], ["A.h:1:4", "B.cpp:9:1"]]
        self.assertEqual(orders.order("f", places, 3), [[0, 2], 1])
        self.assertIsNone(x87.Orders.order(orders, "g", places, 4))

    def through_a_variable(self, places, order):
        """float sum = a + b; return sum + c; with this order in the table"""
        orders = x87.Orders("", TYPES)
        orders.functions, orders.expressions = {"f": {" ".join(sorted(set(places))): order}}, {}
        orders.place = lambda location: [places[int(location) - 1]]
        return orders.rewrite("f", [f"  {line}" for line in (
            "%sum = alloca float, align 4",
            *(f"%{number} = load float, ptr %{name}, align 4" for number, name in enumerate("abc", 1)),
            "%4 = fadd float %1, %2, !dbg !1",
            "store float %4, ptr %sum, align 4",
            "%5 = load float, ptr %sum, align 4",
            "%6 = fadd float %5, %3, !dbg !2",
        )])

    def test_order_that_mixes_two_statements(self):
        lines = self.through_a_variable(["A.cpp:1:15", "A.cpp:2:12"], [[1, 2], 0])
        self.assertIn('  %"6.order2" = fadd double %"6.operand1", %"6.operand2", !dbg !2', lines)
        self.assertIn('  %"6.operand0" = fpext float %1 to double, !dbg !2', lines)
        self.assertIn("  %4 = fadd float %1, %2, !dbg !1", lines)

    def test_statements_of_a_macro_are_not_mixed(self):
        lines = self.through_a_variable(["A.cpp:1:15", "A.cpp:1:15"], [[1, 2], 0])
        self.assertEqual(lines[-1], "  %6 = fadd float %5, %3, !dbg !2")


if __name__ == "__main__":
    unittest.main()
