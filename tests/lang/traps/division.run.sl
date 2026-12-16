//@ rule: trap.division
fun div(a: i64, b: i64) -> i64 { return a / b; }
fun rem(a: i64, b: i64) -> i64 { return a % b; }
fun big(a: bigint, b: bigint) -> bigint { return a / b; }
fun main() {
    println(f"{div(7, 2)} {rem(-7, 2)} {big(-7, 2)}");
    println(f"{1.0 / 0.0}");
}
