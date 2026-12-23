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

fun wait_inside(started: *sync.Atomic![bool], drops: *sync.Atomic![i64]) {
    const _d = CountDrop.{ count: drops };
    const c = cor forever(started, drops);
    wait c;
}

/// The wait that has to end is in a function that the task has called.
fun outer(started: *sync.Atomic![bool], drops: *sync.Atomic![i64]) {
    const _d = CountDrop.{ count: drops };
    yield;
    wait_inside(started, drops);
}

fun main() {
    const started = sync.Atomic![bool]();
    const drops = sync.Atomic![i64]();
    const t = cor outer(started.&, drops.&);
    for not started.load() { yield; }
    // So that the task most likely waits by now; it may also be on its way.
    for _ <- 0..2000 { yield; }
    t.cancel();
    println(f"{drops.load()} destructors");
}
