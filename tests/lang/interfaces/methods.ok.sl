//@ rule: interface.methods
interface Same { fun same(self: *Self, other: *Self) -> bool; }
interface Near { fun near(self: *Self, other: *Near) -> bool; fun at(self: *Self) -> i64; }
struct P {
    x: i64;
    fun same(self: *Self, other: *Self) -> bool { return self.x == other.x; }
    fun near(self: *Self, other: *Near) -> bool { return self.x == other.at(); }
    fun at(self: *Self) -> i64 { return self.x; }
}
fun f![T: Same](a: *T) -> bool { return a.same(a); }
fun g(a: *Near) -> bool { return a.near(a); }
fun main() { const p = P.{ x: 1 }; println(f(p.&) and g(p.& as *Near)); }
