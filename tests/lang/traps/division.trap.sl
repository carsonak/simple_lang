//@ rule: trap.division
//@ trap: RT0001
fun div(a: i64, b: i64) -> i64 { return a / b; }
fun main() { println(f"{div(7, 0)}"); }
