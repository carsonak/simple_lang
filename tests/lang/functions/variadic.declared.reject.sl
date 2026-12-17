//@ rule: fun.rest
fun a(...xs: []i64, n: i64) {}        //~ P0016
fun b(...xs: []i64, ...ys: []i64) {}  //~ P0016
fun c(...xs: i64) {}                  //~ P0016
fun d(...xs: []i64 = []) {}           //~ P0016
extern "C" fun e(n: i32 = 1);         //~ P0016
interface I { fun m(self: *Self, ...xs: []i64); } //~ P0016
fun main() {
    const f = fun(n: i64 = 1) -> i64 { return n; }; //~ P0016
}
