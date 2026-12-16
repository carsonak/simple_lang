//@ rule: trap.overflow
//@ trap: RT0016
fun f(a: u8, b: u8) -> u8 { return a + b; }
fun main() { println(f"{f(250, 10)}"); }
