//@ rule: op.iter_move
import std.collections;
struct Lends { n: i64; op iter_move(self: *Self) -> collections.DequeItems![i64] { panic(""); } } //~ S0060
fun main() {
    const a = [String("a")];
    for x <- a { const mine = move x; } //~ S0024
    for x <- move a { const mine = move x; }
    println(a[0]); //~ S0012
    const v = collections.Vec.from(["a"]);
    for x <- move v {}
    println(v.len()); //~ S0012
}
