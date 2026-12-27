import re
import unittest

from float_orders_lib.pointers import OUTSIDE, Pointers


def pointers(*lines):
    return Pointers([f"  {line}" for line in lines], re.compile("@llvm.lifetime"))


class PointersTest(unittest.TestCase):
    def test_address_in_a_variable(self):
        found = pointers("%a = alloca %struct.Matrix, align 4", "%p = alloca ptr, align 8", "store ptr %a, ptr %p, align 8, !dbg !1",
                         "%1 = load ptr, ptr %p, align 8, !dbg !2", "%2 = getelementptr %struct.Matrix, ptr %1, i32 0, i32 %n")
        self.assertEqual(found.leads("%2"), {"%a"})
        self.assertEqual(found.leads("%argument"), {OUTSIDE})
        self.assertEqual(found.leads("@global"), {OUTSIDE})

    def test_order_does_not_matter(self):
        found = pointers("%a = alloca i32", "%b = alloca i32", "%p = alloca ptr", "%1 = load ptr, ptr %p",
                         "%2 = select i1 true, ptr %1, ptr %b", "store ptr %a, ptr %p")
        self.assertEqual(found.leads("%2"), {"%a", "%b"})

    def test_address_that_a_call_gets(self):
        lines = "%a = alloca i32", "%b = alloca ptr", "%c = alloca i32", "store ptr %a, ptr %b"
        self.assertEqual(pointers(*lines, "call void @llvm.lifetime.start.p0(ptr %b)").leads("%argument"), {OUTSIDE})
        found = pointers(*lines, "%1 = call noundef ptr @f(ptr noundef %b), !dbg !3")
        for name in "%argument", "%1":
            self.assertEqual(found.leads(name), {OUTSIDE, "%a", "%b"})

    def test_address_that_is_stored_elsewhere(self):
        found = pointers("%a = alloca i32", "%b = alloca i32", "store ptr %a, ptr %argument", "%1 = load ptr, ptr @global")
        self.assertEqual(found.leads("%1"), {OUTSIDE, "%a"})

    def test_copy_of_a_struct(self):
        found = pointers("%a = alloca i32", "%b = alloca { ptr, i32 }", "%c = alloca { ptr, i32 }", "store ptr %a, ptr %b",
                         "call void @llvm.memcpy.p0.p0.i64(ptr align 8 %c, ptr align 8 %b, i64 16, i1 false)",
                         "%1 = load ptr, ptr %c")
        self.assertEqual(found.leads("%1"), {"%a"})


if __name__ == "__main__":
    unittest.main()
