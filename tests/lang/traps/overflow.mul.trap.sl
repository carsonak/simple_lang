//@ rule: trap.overflow
//@ trap: RT0016
fun f(a: i128, b: i128) -> i128 { return a * b; }
fun main() { println(f"{f(170141183460469231731687303715884105727, 2)}"); }
