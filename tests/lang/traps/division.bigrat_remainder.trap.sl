//@ rule: trap.division
//@ trap: RT0001
fun rem(a: bigrat, b: bigrat) -> bigrat { return a % b; }
fun main() { println(f"{rem(7, 0)}"); }
