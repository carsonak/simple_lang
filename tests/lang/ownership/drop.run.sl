//@ rule: drop.scope
//@ rule: drop.structural
//@ rule: drop.temporary
//@ rule: move.parameter
//@ rule: move.match
import std.core;
struct D { id: i64; fun drop(self: *mut Self) { print(f"-{self.id} "); } }
struct Pair { a: D; b: D; fun drop(self: *mut Self) { print("pair "); } }
fun make(n: i64) -> D { return D.{ id: n }; }
fun take(d: D) { print("take "); }
fun early(c: bool) { const a = make(1); if c { return; } const b = make(2); }
fun main() {
    { const a = make(1); const b = make(2); print("in "); }
    println("");
    early(true); early(false);
    println("");
    { const p = Pair.{ a: make(1), b: make(2) }; }
    println("");
    _ = make(5); print("next "); make(6); print("next ");
    println("");
    const m = make(7); take(move m); println("after");
    const o = core.Option![D].Some(make(8));
    match move o { core.Option.Some(d) => { print(f"got {d.id} "); } core.Option.None => {} }
    println("");
    for i <- 0..3 { const d = make(i); if i == 1 { break; } }
    println("");
}
