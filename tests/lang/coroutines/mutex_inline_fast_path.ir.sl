//@ rule: coroutine.lock
//@ flags: -O2
// Calling Mutex.lock() inside a coroutine inlines the atomic fast path directly into the caller
// without allocating a callee coroutine frame on the uncontended path.
import std.sync;

@[noinline]
fun bump_many(m: *sync.Mutex![i64], n: i64) -> i64 {
    var sum = 0;
    for _ <- 0..n {
        var g = m.lock();
        g.* += 1;
        sum = g.*;
    }
    return sum;
}

fun main() {
    const m = sync.Mutex(0);
    const t = cor bump_many(m.&, 8);
    println(f"{wait t}");
}

// The caller's coroutine resume function tries the atomic fast path directly.
// CHECK-LABEL: define internal {{.*}} @"_.bump_many$coro.resume"(
// CHECK: call {{.*}} @slang_rt_mutex_try_lock_fast(
// CHECK-NOT: @"std.sync.Mutex!i64.lock$coro"
// CHECK: {{^}}}
