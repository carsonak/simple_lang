//@ rule: trap.overflow
//@ trap: RT0016
fun f(a: u200, b: u200) -> u200 { return a * b; }
fun main() { println(f"{f(1 << 100, 1 << 100)}"); }
