//@ rule: coroutine.cancel
//@ timeout: 10
//@ matrix: workers=1
//@ matrix: workers=2,4,64 monitor=on,off
import std.sync;

/// Never waits, but `cor` starts it.
fun work(started: *sync.Atomic![bool], stop: *sync.Atomic![bool]) {
    started.store(true);
    for not stop.load() { }
}

/// Nothing sets `stop`: only cancelling ends the loop.
fun main() {
    const started = sync.Atomic![bool]();
    const stop = sync.Atomic![bool]();
    const t = cor work(started.&, stop.&);
    for not started.load() { yield; }
    t.cancel();
    println("cancelled");
}
