//@ rule: trap.number
//@ trap: RT0006
fun main() { println(f"{bigfloat.from_i64(1 << 40, 64).exp() > 1 as bigfloat}"); }
