//@ rule: trap.panic
//@ trap: RT0014
fun main() { const n = 3; panic(f"no more than {n}"); }
