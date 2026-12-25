//@ rule: trap.division
//@ trap: RT0001
fun rem(a: bigfloat, b: bigfloat) -> bigfloat { return a % b; }
fun main() { println(f"{rem(7, 0)}"); }
