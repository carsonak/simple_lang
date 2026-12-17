//@ rule: type.index
struct S { a: i64; fun f(self: *Self) {} }
fun f(v: str, n: *i64, s: S) {
    _ = v[0];   //~ S0013
    _ = n[0];   //~ S0013
    s[0].f();   //~ S0013
    _ = s[1];   //~ S0013
}
