//@ rule: trap.division
//@ trap: RT0001
fun rem(a: i64, b: i64) -> i64 { return a % b; }
fun main() { println(f"{rem(7, 0)}"); }
