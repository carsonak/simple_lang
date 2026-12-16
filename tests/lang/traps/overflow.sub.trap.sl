//@ rule: trap.overflow
//@ trap: RT0016
fun f(a: usize, b: usize) -> usize { return a - b; }
fun main() { println(f"{f(0, 1)}"); }
