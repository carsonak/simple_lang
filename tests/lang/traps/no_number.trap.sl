//@ rule: trap.number
//@ trap: RT0006
fun whole(x: f64) -> bigint { return x as bigint; }
fun main() { println(f"{whole(0.0 / 0.0)}"); }
