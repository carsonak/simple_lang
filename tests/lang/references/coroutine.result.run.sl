//@ rule: share.coroutines
import std.sync;
fun take(m: *sync.Mutex![i64]) -> i64 { const g = m.lock(); return g.*; }
fun make() -> sync.Arc![sync.Mutex![i64]] { return sync.Arc(sync.Mutex(1)); }
fun main() {
    const m = sync.Mutex(5);
    println(wait cor take(m.&));
    const made = wait cor make();
    println(wait cor take(made.*.&));
}
