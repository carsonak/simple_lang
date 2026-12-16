//@ rule: name.known
struct P { x: i64; fun f(self: *Self) {} }
fun f(p: P) -> i64 { p.f(); return p.x; }
