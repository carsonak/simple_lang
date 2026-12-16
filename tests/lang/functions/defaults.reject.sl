//@ rule: fun.defaults
struct S { pub fun m(self: *Self, a: i64 = 1, b: i64) {} }  //~ P0014
fun f(a: i64 = 1, b: i64) {}                                //~ P0014
fun g(a: i64 = 1, b: i64 = 2, c: i64, d: i64 = 4) {}        //~ P0014
