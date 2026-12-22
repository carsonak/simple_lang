//@ rule: coroutine.value
//@ matrix: workers=1,2,4
import std.core;
import std.sync;
struct Shared { lock: sync.RwLock![i64]; reading: sync.Atomic![i64]; }
fun read(s: *Shared) -> i64 {
    const value = s.lock.read();
    _ = s.reading.fetch_add(1);
    for s.reading.load() < 2 { yield; } // the other one reads too
    return value.*;
}
fun add(s: *Shared, rounds: i64) {
    for _ <- 0..rounds { var value = s.lock.write(); value.* += 1; }
}
fun main() {
    const s = Shared.{ lock: sync.RwLock(5), reading: sync.Atomic(initial: 0) };
    const a = cor read(s.&); const b = cor read(s.&);
    println(f"{wait a + wait b}");
    const c = cor add(s.&, 1000); const d = cor add(s.&, 1000);
    wait c; wait d;
    println(f"{s.lock.read().*}");

    const mutex = sync.Mutex(1);
    { const held = mutex.try_lock(); println(f"{held.is_some()} {mutex.try_lock().is_none()}"); }
    println(mutex.try_lock().is_some());

    const group = sync.WaitGroup();
    group.wait();
    println("nothing to wait for");
}
