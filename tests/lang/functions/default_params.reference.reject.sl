//@ rule: fun.defaults_params
import std.collections;
struct Name { text: str; }
fun same(a: str, b: str = a) {}                                          //~ S0041
fun view(v: *mut collections.Vec![i64], all: []i64 = v.as_slice()) {}    //~ S0041
fun wraps(a: str, n: Name = Name.{ text: a }) {}                         //~ S0041
fun any_type![T: Copy](a: T, b: T = a) {}                                //~ S0041
