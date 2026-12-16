//@ rule: fun.defaults
const N = 3;
struct S { n: i64; fun make(n: i64 = N) -> Self { return S.{ n: n }; } }
fun f(a: i64, b: i64 = N) -> i64 { return a + b; }
fun zero![T](a: T, b: T = T()) -> T { return b; }
fun main() {
    const N = 100;
    println(f"{f(1)} {N} {S.make().n} {zero(7)}");
}
