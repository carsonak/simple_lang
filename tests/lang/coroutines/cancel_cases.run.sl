//@ rule: coroutine.cancel_cases
import std.sync;

struct LogDrop {
    count: *sync.Atomic![i64];
}

impl Drop for LogDrop {
    fun drop(self: *mut Self) {
        _ = self.count.fetch_add(1);
    }
}

fun bump(count: *sync.Atomic![i64]) -> i64 {
    yield;
    _ = count.fetch_add(10);
    return 10;
}

struct WaitInDrop {
    count: *sync.Atomic![i64];
}

impl Drop for WaitInDrop {
    fun drop(self: *mut Self) {
        const t = cor bump(self.count);
        _ = wait t;
    }
}

fun child_waiter(ready: *sync.Atomic![bool], drops: *sync.Atomic![i64]) {
    const _g = LogDrop.{ count: drops };
    ready.store(true);
    for {
        yield;
    }
}

fun parent_waiter(ready: *sync.Atomic![bool], drops: *sync.Atomic![i64]) {
    const _g = LogDrop.{ count: drops };
    const c = cor child_waiter(ready, drops);
    wait c;
}

fun quick_done(drops: *sync.Atomic![i64]) -> i64 {
    const _g = LogDrop.{ count: drops };
    return 7;
}

fun with_waiting_drop(count: *sync.Atomic![i64]) {
    const _w = WaitInDrop.{ count: count };
    yield;
}

fun main() {
    // 1. Cancel during wait: both parent and child destructors run.
    const ready = sync.Atomic![bool]();
    const drops = sync.Atomic![i64]();
    const p = cor parent_waiter(ready.&, drops.&);
    for not ready.load() {
        yield;
    }
    p.cancel();

    // 2. Cancel before start / immediately.
    const imm = cor quick_done(drops.&);
    imm.cancel();

    // 3. Cancel after completion.
    const fin = cor quick_done(drops.&);
    for not fin.is_done() {
        yield;
    }
    fin.cancel();

    // 4. Destructor that waits on a child coroutine.
    const wcount = sync.Atomic![i64]();
    const wd = cor with_waiting_drop(wcount.&);
    wait wd;

    println(f"{drops.load()} {wcount.load()}");
}
