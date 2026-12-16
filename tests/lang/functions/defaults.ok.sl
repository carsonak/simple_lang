//@ rule: fun.defaults
struct S { pub fun m(self: *Self, a: i64, b: i64 = 2) -> i64 { return a + b; } }
fun f(a: i64, b: i64 = 2, c: i64 = 3) -> i64 { return a + b + c; }
fun g(s: *S) -> i64 { return f(1) + f(1, 1) + s.m(1); }
