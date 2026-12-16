//@ rule: trap.overflow
//@ trap: RT0016
fun f![T: Numeric](a: T, b: T) -> T { return a + b; }
fun main() { println(f"{f(127 as i8, 1 as i8)}"); }
