//@ rule: trap.assert
//@ trap: RT0015
fun main() { const a = 2; assert(a + a == 5); }
