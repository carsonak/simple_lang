//@ rule: coroutine.cancel
//@ timeout: 60
//@ matrix: level=0,2
// A task cancelled while it adds to a map or clears it. The destructor of the keys can wait, so
// each call that destroys one is a place where the task can end. Every key is destroyed once, and a
// map that belongs to somebody else has whole entries only.
import std.collections;
import std.core;
import std.sync;
import std.time;

/// Counts calls. In call `at` it says so on `news`, and waits for something on `go`.
struct Stop {
    at: i64;
    count: sync.Atomic![i64];
    news: Chan![bool];
    go: Chan![()];

    fun new(at: i64) -> Self {
        return Stop.{ at: at, count: sync.Atomic(initial: 0), news: Chan![bool](cap: 1),
                      go: Chan![()](cap: 1) };
    }
    fun reached(self: *Self) {
        if self.count.fetch_add(1) + 1 == self.at {
            self.news <- true;
            _ = <-self.go;
        }
    }
}

struct Key {
    n: i64;
    stop: *Stop;
    is_quiet: bool;

    op ==(self: *Self, other: *Self) -> bool { return self.n == other.n; }
    op hash(self: *Self, h: *mut core.Hasher) { h.add(self.n.&); }
    fun drop(self: *mut Self) {
        if not self.is_quiet { self.stop.reached(); }
    }
}

fun key(n: i64, stop: *Stop) -> Key { return Key.{ n: n, stop: stop, is_quiet: false }; }

/// As many as fit in 16384 slots, so that the next one makes the map grow. A loop may do some thousand
/// rounds before it notices that its task was cancelled.
const FULL: i64 = 14_336;

fun full_map(stop: *Stop) -> collections.HashMap![Key, i64] {
    var map = collections.HashMap![Key, i64]();
    for n <- 0..FULL { _ = map.insert(key(n, stop), n * 3); }
    assert(map.len() as i64 == FULL and map.cap() as i64 == FULL);
    assert(stop.count.load() == 0);
    return map;
}

/// Destroys a key first, so that it can be cancelled there and only notices in what comes next.
fun add(map: *mut collections.HashMap![Key, i64], stop: *Stop) {
    drop(key(-1, stop));
    _ = map.insert(key(FULL, stop), FULL * 3);
}

fun clear(map: *mut collections.HashMap![Key, i64], stop: *Stop) {
    map.clear();
    stop.news <- false;
}

fun open_soon(go: Chan![()]) { time.sleep(time.millis(2)); go <- (); }

/// Lets `task` go on after it was cancelled.
fun cancel(task: Task![()], stop: *Stop) {
    const _opening = cor open_soon(stop.go);
    task.cancel();
}

fun cut_growth() {
    const stop = Stop(1);
    var length: i64 = 0;
    {
        var map = full_map(stop.&);
        const adding = cor add(map.&mut, stop.&);
        assert(<-stop.news);
        cancel(move adding, stop.&);
        length = map.len() as i64;
        assert(length == FULL or length == FULL + 1);
        for n <- 0..length {
            const wanted = Key.{ n: n, stop: stop.&, is_quiet: true };
            assert(map[core.lent(wanted.&)] == n * 3);
        }
    }
    // Those in the map, the first one of the task, and the one that it wanted to add, if it did.
    const ended = stop.count.load();
    assert(ended == 1 + FULL or ended == 1 + FULL + 1);
    assert(ended >= 1 + length);
}

/// Cancels a task in the second destructor of a map's keys.
fun cut_clear(by_method: bool) {
    const stop = Stop(2);
    {
        var map = full_map(stop.&);
        const clearing = if by_method { yield cor map.clear(); } else { yield cor clear(map.&mut, stop.&); };
        assert(<-stop.news);
        cancel(move clearing, stop.&);
        assert(map.len() as i64 + stop.count.load() == FULL);
    }
    assert(stop.count.load() == FULL);
}

fun main() {
    cut_growth();
    cut_clear(false);
    cut_clear(true);
    println("done");
}
