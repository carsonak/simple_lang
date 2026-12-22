//@ rule: coroutine.fair
//@ timeout: 10
//@ matrix: workers=1
//@ matrix: workers=2,4,64 monitor=on,off
import std.sync;

fun set(flag: *sync.Atomic![bool]) { flag.store(true); }

/// Never waits, so it keeps its thread until another one has run `set`.
fun spin(flag: *sync.Atomic![bool]) { for not flag.load() { } }

/// A single worker needs the monitor to see that it is stuck.
fun main() {
    const flag = sync.Atomic![bool]();
    const t = cor set(flag.&);
    spin(flag.&);
    wait t;
    println("set");
}
