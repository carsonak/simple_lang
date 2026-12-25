//@ rule: op.waits
// Calling a function that somebody gave is not waiting, and neither is an operator beside one that
// waits.
import std.collections;
import std.sync;

struct Ranked {
    n: i64;
    rank: fun(i64) -> i64;
    op ==(self: *Self, other: *Self) -> bool { return (self.rank)(self.n) == (other.rank)(other.n); }
    op <=>(self: *Self, other: *Self) -> Ordering { return (self.rank)(self.n) <=> (other.rank)(other.n); }
}

struct Counter {
    hits: sync.Atomic![i64];
    total: sync.Mutex![i64];
    op ==(self: *Self, other: *Self) -> bool { return self.hits.load() == other.hits.load(); }
    op +(self: *Self, other: *Self) -> Self {
        return Counter.{ hits: sync.Atomic(initial: 0),
                         total: sync.Mutex(self.total.lock().* + other.total.lock().*) };
    }
}

fun main() {
    const last_digit = fun(n: i64) -> i64 { return n % 10; };
    var all = collections.Vec.from([Ranked.{ n: 19, rank: last_digit }, Ranked.{ n: 32, rank: last_digit }]);
    collections.sort(all[..]);
    println(f"{all[0].n} {all[0] == all[1]}");
    const a = Counter.{ hits: sync.Atomic(initial: 1), total: sync.Mutex(2) };
    const b = Counter.{ hits: sync.Atomic(initial: 1), total: sync.Mutex(3) };
    println(f"{a == b} {(a + b).total.lock().*}");
}
