//@ rule: type.index
import std.collections;
struct S { a: i64; fun f(self: *Self) {} }
fun f(v: collections.Vec![collections.Vec![i64]], s: S) {
    v[0].len(); //~ S0013
    s[0].f();   //~ S0013
    _ = s[1];   //~ S0013
}
