//@ rule: coroutine.lock
//@ trap: RT0023
import std.sync;
fun count(m: *sync.Mutex![i64]) { m.lock().* += 1; }
fun work(m: *sync.Mutex![i64]) {
    const _guard = m.lock();
    count(m); // called without `cor`, so it is the same coroutine
}
fun main() {
    const m = sync.Mutex(0);
    const t = cor work(m.&);
    wait t;
}
