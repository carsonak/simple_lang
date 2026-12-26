//@ rule: coroutine.lock
//@ matrix: workers=1,2,4
// Hogging a Semaphore or a RwLock write lock does not starve a waiting coroutine, and a waiting
// RwLock writer blocks new readers from starving it.
import std.sync;
import std.time;

struct SemShared { sem: sync.Semaphore; is_done: sync.Atomic![bool]; }

fun sem_hog(shared: *SemShared) {
    for not shared.is_done.load() {
        shared.sem.acquire();
        time.sleep(time.millis(1));
        shared.sem.release();
    }
}

struct RwShared { lock: sync.RwLock![i64]; is_done: sync.Atomic![bool]; }

fun rw_write_hog(shared: *RwShared) {
    for not shared.is_done.load() {
        var g = shared.lock.write();
        g.* += 1;
        time.sleep(time.millis(1));
    }
}

fun rw_read_hog(shared: *RwShared) {
    for not shared.is_done.load() {
        const _g = shared.lock.read();
        time.sleep(time.millis(1));
    }
}

fun main() {
    const s = SemShared.{ sem: sync.Semaphore(1), is_done: sync.Atomic(initial: false) };
    const sh = cor sem_hog(s.&);
    for _ <- 0..4 {
        time.sleep(time.millis(2));
        s.sem.acquire();
        s.sem.release();
    }
    s.is_done.store(true);
    wait sh;

    const rw = RwShared.{ lock: sync.RwLock(0), is_done: sync.Atomic(initial: false) };
    const wh = cor rw_write_hog(rw.&);
    for _ <- 0..4 {
        time.sleep(time.millis(2));
        const _g = rw.lock.write();
    }
    rw.is_done.store(true);
    wait wh;

    const rw2 = RwShared.{ lock: sync.RwLock(0), is_done: sync.Atomic(initial: false) };
    const rh1 = cor rw_read_hog(rw2.&);
    const rh2 = cor rw_read_hog(rw2.&);
    for _ <- 0..4 {
        time.sleep(time.millis(2));
        var g = rw2.lock.write();
        g.* += 1;
    }
    rw2.is_done.store(true);
    wait rh1;
    wait rh2;
    println("semaphore and rwlock fair");
}
