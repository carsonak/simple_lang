//@ rule: coroutine.deadlock
//@ trap: RT0026
import std.sync;
fun main() { const wg = sync.WaitGroup(); wg.add(1); wg.wait(); }
