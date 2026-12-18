//@ rule: fun.defaults
fun three() -> i64 { return 3; }
struct S { n: i64; fun make(n: i64 = three()) -> Self { return S.{ n: n }; } }
fun f(a: i64, b: i64 = three()) -> i64 { return a + b; }
fun zero![T](a: T, b: T = T()) -> T { return b; }
fun main() {
    const three = 100;
    println(f"{f(1)} {three} {S.make().n} {zero(7)}");
}
