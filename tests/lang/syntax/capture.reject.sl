//@ rule: fun.capture
struct P { x: i64; }
fun main() {
    const p = P.{ x: 1 };
    const f = fun[p.x]() -> i64 { return 1; }; //~ P0015
    const g = fun[p.x + 1]() -> i64 { return 1; }; //~ P0015
}
