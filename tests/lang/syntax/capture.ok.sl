//@ rule: fun.capture
struct P { x: i64; }
fun main() {
    const p = P.{ x: 1 };
    const x = p.x;
    const f = fun[x, p.&]() -> i64 { return x + p.x; };
    println(f"{f()}");
}
