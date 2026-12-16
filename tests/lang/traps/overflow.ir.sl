//@ rule: trap.overflow
//@ flags: -O1
// Optimised builds wrap, and promise LLVM nothing about overflow.
@[noinline]
fun add(a: i64, b: i64) -> i64 { return a + b; }
// CHECK: define {{.*}}i64 @_.add(
// CHECK-NOT: overflow
// CHECK: add i64
// CHECK-NOT: overflow
// CHECK: ret i64
fun main() { println(f"{add(1, 2)}"); }
