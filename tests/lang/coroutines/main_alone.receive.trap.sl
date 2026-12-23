//@ rule: coroutine.deadlock
//@ trap: RT0026
// No coroutine was ever started, so nobody can send.
fun main() { const ch = Chan![i64](); println(<-ch); }
