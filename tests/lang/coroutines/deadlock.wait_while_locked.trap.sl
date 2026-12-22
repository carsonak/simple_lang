//@ rule: coroutine.deadlock
//@ trap: RT0026
//@ matrix: workers=1,2,4 monitor=on,off
import std.sync;
fun add(m: *sync.RwLock![i64]) { m.write().* += 1; }
fun main() {
    const m = sync.RwLock(0);
    var guard = m.write();
    guard.* = 1;
    const t = cor add(m.&);
    wait t;
}
