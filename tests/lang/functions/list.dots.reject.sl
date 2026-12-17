//@ rule: fun.list
fun a(...xs: []i64) {}                           //~ P0017
fun b(n: i64, ...xs: []i64) {}                   //~ P0017
interface I { fun m(self: *Self, ...xs: []i64); } //~ P0017
fun main() {
    const some = [1, 2];
    a(...some);                                  //~ P0017
    const f = fun(...xs: []i64) {};              //~ P0017
}
