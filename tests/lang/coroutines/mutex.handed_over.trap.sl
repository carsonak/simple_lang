//@ rule: coroutine.lock
//@ trap: RT0023
//@ matrix: workers=1
import std.sync;
fun work(m: *sync.Mutex![i64]) {
    const _guard = m.lock(); // waits, and gets the lock from `main`
    m.lock().* += 1;
}
fun main() {
    const m = sync.Mutex(0);
    const guard = Option![sync.MutexGuard![i64]].Some(m.lock());
    const t = cor work(m.&);
    yield; // with one worker, `work` waits when this goes on
    { const _gone = move guard; }
    wait t;
}
