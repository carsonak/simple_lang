//@ rule: coroutine.wait
//@ matrix: workers=1
//@ matrix: workers=2,4,64 monitor=on,off
import std.sync;

struct DropCount {
    n: *sync.Atomic![i64];
    fun drop(self: *mut Self) {
        _ = self.n.fetch_add(1);
    }
}

fun spin(started: *sync.Atomic![bool], drops: *sync.Atomic![i64]) {
    const _g = DropCount.{ n: drops };
    yield;
    started.store(true);
    for { }
}

fun peer_work() -> i64 {
    yield;
    return 42;
}

fun main() {
    const started = sync.Atomic![bool]();
    const drops = sync.Atomic![i64]();
    const t = cor spin(started.&, drops.&);
    for not started.load() {
        yield;
    }
    const p = cor peer_work();
    const v = wait p;
    t.cancel();
    println(f"{v} {drops.load()}");
}
