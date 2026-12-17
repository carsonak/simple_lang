//@ rule: struct.literal
struct P { x: i64; y: i64; fun new(x: i64, y: i64 = 2) -> Self { return P.{ x: x, y: y }; } }
fun sum(p: P) -> i64 { return p.x + p.y; }
fun main() {
    const a: P = .{ x: 1, y: 1 };
    println(f"{sum(a)} {sum(P(1))} {sum(P(1, y: 5))} {sum(.{ y: 7, x: 1 })}");
}
