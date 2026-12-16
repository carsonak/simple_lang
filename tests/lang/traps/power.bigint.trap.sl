//@ rule: trap.power
//@ trap: RT0005
fun pow(a: bigint, n: i64) -> bigint { return a ** n; }
fun main() { println(f"{pow(3, -1)}"); }
