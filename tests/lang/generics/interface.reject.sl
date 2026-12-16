//@ rule: generic.interface
interface Shape { fun area(self: *Self) -> i64; }
struct Dot { x: i64; }
struct Odd { x: i64; fun area(self: *Self) -> str { return "a"; } }
fun twice![T: Shape](x: *T) -> i64 { return 2 * x.area(); }
fun f(d: *Dot, o: *Odd) {
    _ = twice(d); //~ S0008
    _ = twice(o); //~ S0008
}
