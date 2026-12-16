//@ rule: trap.power
//@ trap: RT0005
fun pow(a: i64, n: i64) -> i64 { return a ** n; }
fun main() { println(f"{pow(3, -1)}"); }
