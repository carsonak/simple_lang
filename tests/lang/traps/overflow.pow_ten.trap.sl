//@ rule: trap.overflow
//@ trap: RT0016
// Here a square overflows on the way, not only the last product.
fun f(a: i64, b: i64) -> i64 { return a ** b; }
fun main() { println(f"{f(10, 19)}"); }
