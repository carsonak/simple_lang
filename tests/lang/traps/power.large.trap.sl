//@ rule: trap.power
//@ trap: RT0005
fun pow(a: bigint, n: bigint) -> bigint { return a ** n; }
fun main() { println(f"{pow(2, 18446744073709551617)}"); }
