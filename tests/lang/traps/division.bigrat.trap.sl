//@ rule: trap.division
//@ trap: RT0001
fun div(a: bigrat, b: bigrat) -> bigrat { return a / b; }
fun main() { println(f"{div(7, 0)}"); }
