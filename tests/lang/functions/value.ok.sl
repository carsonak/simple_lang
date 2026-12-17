//@ rule: fun.value
extern "C" fun e(n: i32);
interface I { fun m(self: *Self, n: i64); }
fun named(n: i64, by: i64 = 2) -> i64 { return n * by; }
fun main() {
    const f = fun(n: i64) -> i64 { return n; };
    const g = named;
    println(f"{f(1)} {g(1, 2)} {named(1)}");
}
