//@ rule: coroutine.fair
//@ timeout: 10
//@ matrix: workers=1
//@ matrix: workers=2,4,64 monitor=on,off
import std.sync;

/// Wakes `main`, then keeps its thread until `main` has started another task.
fun send_then_spin(ch: Chan![i64], stop: *sync.Atomic![bool]) {
    ch <- 1;
    for not stop.load() { }
}

fun set(stop: *sync.Atomic![bool]) { stop.store(true); }

/// `main` blocks and goes on. What it starts afterwards has to run too.
fun main() {
    const ch = Chan![i64](cap: 1);
    const stop = sync.Atomic![bool]();
    const s = cor send_then_spin(ch, stop.&);
    const v = <-ch;
    const t = cor set(stop.&);
    wait t;
    wait s;
    println(f"received {v}");
}
