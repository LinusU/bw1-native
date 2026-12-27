import unittest

import x87_single as x87


def single(*lines, sine=lambda debug: None, returning=(), returns_all=False):
    """The body of a function after the step, without the original's orders."""
    function = x87.Function(False, set(), x87.Source(""), sine, returning, returns_all)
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

    def test_division_by_a_constant_variable_divides(self):
        self.assertTrue(x87.divides_by_variable("/ MaximumSpeed;"))
        self.assertTrue(x87.divides_by_variable("/ (float)MaximumSpeed;"))
        self.assertFalse(x87.divides_by_variable("/ 10.0f * MaximumSpeed;"))
        self.assertFalse(x87.divides_by_variable("/ MAXIMUM_SPEED;"))

    def test_sine_keeps_its_bits_unless_it_was_stored(self):
        call = "%2 = call float @sinf(float %1)"
        product = "%4 = fmul float %2, %3"
        self.assertIn('  %"4.wide" = fmul double %"2.all", %"4.right"', single(call, product))
        self.assertEqual(single(call, product, sine=lambda debug: "stored")[-1], "  %4 = fmul float %2, %3")

    def test_result_returned_in_the_fpu(self):
        returned = single("%2 = call float @cosf(float %1)", "ret float %2", returns_all=True)
        self.assertIn(f'  store double %"2.all", ptr {x87.RESULT}', returned)
        used = single("%2 = call float @angle(float %1)", "%4 = fadd float %2, %3", returning={"angle"})
        self.assertIn(f'  %"2.all" = load double, ptr {x87.RESULT}', used)

    def test_order_must_have_every_operand(self):
        orders = x87.Orders("")
        orders.functions = {}
        orders.expressions = {"A.h:1:2 A.h:1:4": [[0, 2], 1]}
        places = [["A.h:1:2", "B.cpp:9:1"], ["A.h:1:4", "B.cpp:9:1"]]
        self.assertEqual(orders.order("f", places, 3), [[0, 2], 1])
        self.assertIsNone(x87.Orders.order(orders, "g", places, 4))


if __name__ == "__main__":
    unittest.main()
