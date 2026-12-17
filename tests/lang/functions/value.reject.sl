//@ rule: fun.value
extern "C" fun e(n: i32 = 1);                    //~ P0016
interface I { fun m(self: *Self, n: i64 = 1); }  //~ P0016
fun main() {
    const f = fun(n: i64 = 1) -> i64 { return n; }; //~ P0016
}
