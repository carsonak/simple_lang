//@ rule: coroutine.cancel
//@ timeout: 10
//@ matrix: workers=1,2,4,64 monitor=on,off
import std.sync;

struct CountDrop {
    count: *sync.Atomic![i64];
    fun drop(self: *mut Self) { _ = self.count.fetch_add(1); }
}

fun forever(started: *sync.Atomic![bool], drops: *sync.Atomic![i64]) {
    const _d = CountDrop.{ count: drops };
    started.store(true);
    for { yield; }
}

/// As in `cancel_nested_wait`, but the task itself waits.
fun outer(started: *sync.Atomic![bool], drops: *sync.Atomic![i64]) {
    const _d = CountDrop.{ count: drops };
    yield;
    const c = cor forever(started, drops);
    wait c;
}

fun main() {
    const started = sync.Atomic![bool]();
    const drops = sync.Atomic![i64]();
    const t = cor outer(started.&, drops.&);
    for not started.load() { yield; }
    for _ <- 0..2000 { yield; }
    t.cancel();
    println(f"{drops.load()} destructors");
}
