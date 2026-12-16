//@ rule: trap.division
//@ trap: RT0001
fun div(a: bigint, b: bigint) -> bigint { return a / b; }
fun main() { println(f"{div(7, 0)}"); }
