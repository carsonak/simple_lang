//@ rule: coroutine.fair
//@ timeout: 10
//@ matrix: workers=1,2,4,64 monitor=on,off
//@ matrix: workers=1 seed=1,2,3
import std.sync;

fun set(flag: *sync.Atomic![bool]) { flag.store(true); }

/// One worker is enough: whoever yields goes behind the task that is ready.
fun main() {
    const flag = sync.Atomic![bool]();
    const t = cor set(flag.&);
    for not flag.load() { yield; }
    wait t;
    println("set");
}
