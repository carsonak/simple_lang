//@ rule: coro.spawn
//@ matrix: workers=1,2,4,64 monitor=on,off
//@ matrix: workers=1 seed=1,2,3
struct P { x: i64; pub fun new(x: i64) -> P { return P.{ x: x }; } pub fun get(self: *Self) -> i64 { return self.x; } }
fun id![T](x: T) -> T { return x; }
fun show(x: i64) { println(f"shown {x}"); }
fun main() {
    const n = 4;
    const a = cor fun[n]() -> i64 { return n; }();
    const b = cor id(5);
    const c = cor id![i64](6);
    const p = P(3);
    const f = show;
    println(f"{wait a} {wait b} {wait c} {p.get()}");
    const d = cor f(9);
    wait d;
    const e = cor fun() { println("in place"); }();
    wait e;
}
