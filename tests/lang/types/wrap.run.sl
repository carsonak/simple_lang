//@ rule: expr.wrap
fun div(a: i64, b: i64) -> i64 { return a / b; }
fun rem(a: i64, b: i64) -> i64 { return a % b; }
fun main() {
    const least: i64 = -9223372036854775807 - 1;
    println(f"{div(least, -1)} {rem(least, -1)} {-least} {least - 1} {least * -1}");
}
