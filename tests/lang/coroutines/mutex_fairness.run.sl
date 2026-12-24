//@ rule: coroutine.lock
//@ matrix: workers=1,2,4
// A coroutine that takes the lock again and again, and keeps it nearly all the time, does not shut
// out one that waits.
import std.sync;
import std.time;

struct Shared { lock: sync.Mutex![i64]; is_done: sync.Atomic![bool]; }

fun hog(shared: *Shared) {
    for not shared.is_done.load() {
        var turns = shared.lock.lock();
        turns.* += 1;
        time.sleep(time.millis(1));
    }
}

fun main() {
    const shared = Shared.{ lock: sync.Mutex(0), is_done: sync.Atomic(initial: false) };
    const greedy = cor hog(shared.&);
    for _ <- 0..5 {
        time.sleep(time.millis(2));
        const _guard = shared.lock.lock();
    }
    shared.is_done.store(true);
    wait greedy;
    println("had five turns");
}
