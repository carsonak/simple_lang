//@ rule: coroutine.deadlock
//@ trap: RT0026
fun main() { const ch = Chan![i64](cap: 1); ch <- 1; ch <- 2; }
