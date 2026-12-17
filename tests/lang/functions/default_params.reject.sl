//@ rule: fun.defaults_params
import std.collections;
const b = 3;
fun other() -> i64 { return 1; }
// Also when there is a constant or a function of that name.
fun later(a: i64 = b, b: i64 = 1) {}                                     //~ S0059
fun itself(b: i64 = b) {}                                                //~ S0059
fun call(a: i64 = other(), c: i64 = other(), other: i64 = 1) {}          //~ S0059 S0059
fun circle(x: i64 = y, y: i64 = x) {}                                    //~ S0059
fun changes(v: *mut collections.Vec![i64], n: usize = { v.push(1); yield 1; }) {} //~ S0010
fun writes(v: []mut i64, n: i64 = { v[0] = 1; yield 1; }) {}             //~ S0005
struct S {
    n: i64;
    fun method(self: *Self, to: i64 = n) {}                              //~ S0006
    fun after(self: *Self, to: i64 = end, end: i64 = self.n) {}          //~ S0059
}
fun main() { later(); }
