//@ rule: ref.change
import std.collections;
fun main() {
    const first = String("first");
    var text = String("second");
    var a = first.as_str();
    var b = first.as_str();
    var c = first.as_str();
    for _i <- 0..3 { c = b; b = a; a = text.as_str(); }
    println(c);
    text.clear();
    const log = 0;
    var all = collections.Vec![*i64]();
    for _i <- 0..3 { all.push(log.&); }
    println(f"{all.len()}");
}
struct Pair { a: *mut i64; b: i64; }
fun bump(p: Pair) { p.a.* += p.b; }
/// A reference lent inside a value is only lent for the call, like the reference itself.
fun lend(total: *mut i64) -> i64 {
    bump(Pair.{ a: total, b: 1 });
    bump(Pair.{ a: total, b: 2 });
    return total.*;
}
