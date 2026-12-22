//@ rule: coroutine.deadlock
//@ trap: RT0026
import std.sync;
fun main() { const s = sync.Semaphore(1); s.acquire(); s.acquire(); }
