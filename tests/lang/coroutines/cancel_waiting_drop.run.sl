//@ rule: coroutine.cancel
//@ timeout: 10
//@ matrix: workers=1,2,4,64 monitor=on,off
import std.sync;

fun add_ten(count: *sync.Atomic![i64]) -> i64 {
    yield;
    _ = count.fetch_add(10);
    return 10;
}

struct WaitInDrop {
    count: *sync.Atomic![i64];
    fun drop(self: *mut Self) {
        const t = cor add_ten(self.count);
        const added = wait t;
        _ = self.count.fetch_add(added / 10);
    }
}

fun hold(started: *sync.Atomic![bool], count: *sync.Atomic![i64]) {
    const _w = WaitInDrop.{ count: count };
    yield;
    started.store(true);
    for { yield; }
}

/// `cancel` returns when the destructor has run to its end, its own wait
/// included.
fun main() {
    const started = sync.Atomic![bool]();
    const count = sync.Atomic![i64]();
    const t = cor hold(started.&, count.&);
    for not started.load() { yield; }
    t.cancel();
    println(f"the destructor added {count.load()}");
}
