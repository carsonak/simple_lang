//@ rule: share.coroutines
// The guard has to be destroyed by the task that locked, and that task has ended.
import std.core;
import std.sync;
fun grab(m: *sync.Mutex![i64]) -> sync.MutexGuard![i64] { return m.lock(); }
struct Held { guard: sync.MutexGuard![i64]; }
fun hold(m: *sync.Mutex![i64]) -> Held { return Held.{ guard: m.lock() }; }
fun count() -> Option![core.Rc![i64]] { return Option.Some(core.Rc(1)); }
fun main() {
    const m = sync.Mutex(5);
    const a = wait cor grab(m.&); //~ S0043
    drop(move a);
    const b = cor hold(m.&); //~ S0043
    drop(wait b);
    _ = wait cor count(); //~ S0043
}
