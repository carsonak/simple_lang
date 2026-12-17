//@ rule: fun.defaults
// Defaults are checked where they are written, also without a call.
fun h(a: i64, b: i64 = c) {}            //~ S0006
fun i(a: i64 = missing, b: i64 = "x") { //~ S0006 S0010
}
fun j![T](a: T, n: i64 = missing) {}    //~ S0006
struct B![T] { v: T; fun new(v: T, n: i64 = true) -> Self { return B![T].{ v: move v }; } } //~ S0010
struct D { v: i64; fun new(v: i64 = missing) -> Self { return D.{ v: v }; } } //~ S0006
fun k(p: RawPtr = ptr_offset(0 as RawPtr, 1)) {} //~ S0038
