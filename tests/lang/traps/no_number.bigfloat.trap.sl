//@ rule: trap.number
//@ trap: RT0006
fun wide(x: f64) -> bigfloat { return x as bigfloat; }
fun main() { println(f"{wide(1.0 / 0.0)}"); }
