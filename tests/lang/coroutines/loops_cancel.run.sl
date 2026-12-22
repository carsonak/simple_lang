//@ rule: coroutine.wait
// `cancel` ends a coroutine inside any loop, also when its function never waits,
// and its destructors run. Every loop here runs until it is cancelled.
import std.sync;

struct Signals {
    started: sync.Atomic![i64];
    ended: sync.Atomic![i64];
    never: sync.Atomic![bool];
}

/// Tells when its coroutine has started and when it has cleaned up.
struct Mark {
    s: *Signals;
    fun drop(self: *mut Self) { _ = self.s.ended.fetch_add(1); }
}

fun mark(s: *Signals) -> Mark {
    _ = s.started.fetch_add(1);
    return Mark.{ s: s };
}

fun endless(s: *Signals) {
    const _m = mark(s);
    for { }
}

fun inner_of_few(s: *Signals) {
    const _m = mark(s);
    for _i <- 0..4 { for not s.never.load() { } }
}

fun inner_never_runs(s: *Signals, none: i64) {
    const _m = mark(s);
    var turns = 0;
    for not s.never.load() {
        for i <- 0..none { turns += i; }
        for _k <- 0..3 { turns ^= 1; }
    }
    s.ended.store(turns);
}

fun three_deep(s: *Signals) {
    const _m = mark(s);
    var sum = 0;
    for r <- 0..1_000_000_000 {
        for i <- 0..1000 { for j <- 0..1000 { sum ^= i * j + r; } }
    }
    s.ended.store(sum);
}

@[noinline]
fun sum_up(n: i64) -> i64 {
    var sum = 1;
    for i <- 0..n { sum += i; }
    return sum;
}

fun calls(s: *Signals) {
    const _m = mark(s);
    var sum = 0;
    for not s.never.load() { sum ^= sum_up(sum & 63); }
    s.ended.store(sum);
}

fun generic![T](s: *Signals, _x: T) {
    const _m = mark(s);
    for not s.never.load() { }
}

struct Spinner {
    s: *Signals;
    fun spin(self: *Self) {
        const _m = mark(self.s);
        for not self.s.never.load() { }
    }
}

fun stop(name: str, s: *Signals, t: Task![()], before: i64) {
    for s.started.load() == before { yield; }
    t.cancel();
    if s.ended.load() != before + 1 { println(f"{name}: no destructor ran"); }
}

fun main() {
    const s = Signals.{
        started: sync.Atomic![i64](),
        ended: sync.Atomic![i64](),
        never: sync.Atomic![bool](),
    };
    const p = s.&;
    stop("endless", p, cor endless(p), 0);
    stop("inner_of_few", p, cor inner_of_few(p), 1);
    stop("inner_never_runs", p, cor inner_never_runs(p, 0), 2);
    stop("three_deep", p, cor three_deep(p), 3);
    stop("calls", p, cor calls(p), 4);
    stop("generic", p, cor generic(p, "text"), 5);
    const spinner = Spinner.{ s: p };
    stop("method", p, cor spinner.spin(), 6);
    println(f"{s.ended.load()} cancelled");
}
