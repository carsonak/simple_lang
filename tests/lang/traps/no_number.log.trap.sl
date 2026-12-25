//@ rule: trap.number
//@ trap: RT0006
fun main() { println(f"{bigfloat.from_i64(10, 64).log(bigfloat.from_i64(1, 64))}"); }
