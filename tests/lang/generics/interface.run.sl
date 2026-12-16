//@ rule: generic.interface
interface Shape { fun area(self: *Self) -> i64; }
struct Sq { s: i64; fun area(self: *Self) -> i64 { return self.s * self.s; } }
fun twice![T: Shape](x: *T) -> i64 { return 2 * x.area(); }
fun main() { const s = Sq.{ s: 3 }; println(f"{twice(s.&)}"); }
