//@ rule: drop.scope
//@ rule: drop.structural
//@ rule: drop.temporary
//@ rule: move.parameter
//@ rule: move.match
struct D { id: i64; fun drop(self: *mut Self) { print(f"-{self.id} "); } }
struct Pair { a: D; b: D; fun drop(self: *mut Self) { print("pair "); } }
fun make(n: i64) -> D { return D.{ id: n }; }
fun take(d: D) { print("take "); }
fun early(c: bool) { const _a = make(1); if c { return; } const _b = make(2); }
fun main() {
    { const _a = make(1); const _b = make(2); print("in "); }
    println("");
    early(true); early(false);
    println("");
    { const _p = Pair.{ a: make(1), b: make(2) }; }
    println("");
    _ = make(5); print("next "); _ = make(6); print("next ");
    println("");
    const m = make(7); take(move m); println("after");
    const o = Option![D].Some(make(8));
    match move o { Option.Some(d) => { print(f"got {d.id} "); } Option.None => {} }
    println("");
    for i <- 0..3 { const _d = make(i); if i == 1 { break; } }
    println("");
}
