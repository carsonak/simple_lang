//@ rule: trap.panic
import std.core;
enum Shape { Dot, Line(i64) }
fun first(xs: []i64) -> i64 {
    if xs.len() > 0 { return xs[0]; }
    panic("empty");
}
fun sign(n: i64) -> str {
    if n < 0 { return "-"; } elif n > 0 { return "+"; } else { panic("zero has no sign"); }
}
fun length(s: Shape) -> i64 {
    // The type of the result comes from the arm that has a value.
    const n = match s { Shape.Dot => panic("a dot has no length"), Shape.Line(n) => n };
    return n;
}
fun text(o: core.Option![String]) -> String {
    return match move o { core.Option.Some(s) => move s, core.Option.None => panic(f"nothing") };
}
fun either(ok: bool) -> bool { return ok or panic("never reached"); }
fun count(n: i64) -> i64 {
    const xs = :collect { if n > 2 { panic("too many"); } yield :collect [n, n + 1]; };
    return xs[1];
}
fun main() {
    println(f"{first([7, 8])} {sign(-4)} {length(Shape.Line(9))}");
    println(f"{text(core.Option.Some(String("kept")))} {either(true)} {count(2)}");
    if false { const x: i64 = panic("not now"); println(f"{x}"); }
}
