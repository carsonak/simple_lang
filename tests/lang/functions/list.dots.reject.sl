//@ rule: fun.list
fun a(...xs: i64, y: i64) {}                     //~ P0017
fun b(...xs: i64 = [1]) {}                       //~ P0017
fun c(n: i64, ...) {}                            //~ P0017
interface I { fun m(self: *Self, ...xs: i64, y: i64); } //~ P0017
extern "C" fun first(...);                       //~ P0017
extern "C" fun middle(n: i64, ..., m: i64);      //~ P0017
extern "C" fun named(n: i64, ...xs: i64);        //~ P0017
fun ok(...xs: i64) {}
fun main() {
    const some = [1, 2];
    ok(...xs: some);                             //~ P0017
    ok(xs: ...some);                             //~ P0017
    const f = fun(...xs: i64) {};                //~ P0017
}
