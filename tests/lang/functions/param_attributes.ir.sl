import std.core;
// A `*mut T` is the only way to its target, and a `*T` without a cell cannot
// change while the call runs; LLVM is told so.
struct P { x: i64; y: i64; }
@[noinline]
fun sum(p: *P, q: *mut P) -> i64 { q.x = 1; return p.x + p.y; }
@[noinline]
fun peek(c: *core.Cell![i64]) -> i64 { return c.get(); }
// CHECK: define {{.*}} @_.peek(ptr noundef nonnull align 8 captures(none) dereferenceable(8) %0)
// CHECK: define {{.*}} @_.sum(ptr noalias noundef nonnull readonly align 8 captures(none) dereferenceable(16) %0, ptr noalias noundef nonnull align 8 captures(none) dereferenceable(16) %1)
fun main() {
    const a = P.{ x: 2, y: 3 };
    var b = P.{ x: 0, y: 0 };
    const c = core.Cell(4);
    println(sum(a.&, b.&mut) + peek(c.&));
}
