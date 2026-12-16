//@ rule: trap.overflow
//@ trap: RT0016
fun f(a: i64) -> i64 { return -a; }
fun main() { println(f"{f(-9223372036854775808)}"); }
