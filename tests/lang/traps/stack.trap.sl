//@ rule: trap.stack
//@ trap: RT0017
// Many small frames: with --race, the sanitizer runs out of room first.
fun deep(n: i64) -> i64 { if n < 0 { return 0; } return 1 + deep(n + 1) * 3; }
fun main() { println(f"{deep(1)}"); }
