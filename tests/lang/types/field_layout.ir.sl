//@ rule: type.field_order
// Fields are stored largest alignment first, so `Mixed` needs 24 bytes, not
// 32; `@[layout(c)]` keeps the written order.
struct Mixed { a: u8; b: i64; c: u8; d: i64; }
@[layout(c)]
struct Kept { a: u8; b: i64; c: u8; }
// CHECK-DAG: %Mixed = type { i64, i64, i8, i8 }
// CHECK-DAG: %Kept = type { i8, i64, i8 }
fun main() {
    const m = Mixed.{ a: 1, b: 2, c: 3, d: 4 };
    const k = Kept.{ a: 5, b: 6, c: 7 };
    println(f"{m.a + m.c} {m.b + m.d} {k.a + k.c}");
}
