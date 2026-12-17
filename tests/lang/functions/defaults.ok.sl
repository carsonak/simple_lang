//@ rule: fun.defaults
struct S { pub fun m(self: *Self, a: i64, b: i64 = 2) -> i64 { return a + b; } }
fun f(a: i64, b: i64 = 2, c: i64 = 3) -> i64 { return a + b + c; }
fun g(s: *S) -> i64 { return f(1) + f(1, b: 1) + s.m(1); }
fun h(a: i64 = later(), xs: []i64 = [1, 2]) -> i64 { return a + xs[0]; }
fun later() -> i64 { return 1; }
// The rules of the function count for its defaults, not those of its caller.
@[unsafe]
pub fun raw(p: RawPtr = ptr_offset(0 as RawPtr, 1)) {}
fun i() -> i64 { raw(); return h() + h(xs: [3]); }
