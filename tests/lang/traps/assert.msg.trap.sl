//@ rule: trap.assert
//@ trap: RT0015
fun main() { const a = 2; assert(a == 3, msg: f"a is {a}"); }
