//@ rule: trap.division
//@ trap: RT0001
fun div(a: bigfloat, b: bigfloat) -> bigfloat { return a / b; }
fun main() { println(f"{div(7, 0)}"); }
