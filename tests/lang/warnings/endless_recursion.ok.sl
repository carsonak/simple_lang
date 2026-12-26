//@ rule: warn.endless_recursion
//@ flags: --deny-warnings
import std.core;
import std.process;
import std.sync;
import std.time;

const DEBUG = false;

fun fact(n: i64) -> i64 {
    if n <= 1 { return 1; }
    return n * fact(n - 1);
}

fun is_even(n: i64) -> bool {
    if n == 0 { return true; }
    return is_odd(n - 1);
}

fun is_odd(n: i64) -> bool {
    if n == 0 { return false; }
    return is_even(n - 1);
}

fun guard_short_circuit(n: i64) -> bool {
    return n > 0 and guard_short_circuit(n - 1);
}

fun die_or_loop(flag: bool) -> i64 {
    if flag { panic("stop"); }
    return die_or_loop(flag);
}

fun exit_or_loop(flag: bool) -> i64 {
    if flag { process.exit(0); }
    return exit_or_loop(flag);
}

fun try_step(n: i64) -> Result![i64, str] {
    if n == 0 { return Result.Err("done"); }
    return Result.Ok(n - 1);
}

fun retry_with_try(n: i64) -> Result![i64, str] {
    const next = try_step(n)?;
    return retry_with_try(next);
}

// Explicit `for { }` is an intentional endless loop, not endless recursion.
fun server_loop(ch: Chan![i64]) {
    for {
        const v = <-ch;
        println(v);
    }
}

// `cor` spawns asynchronously and returns a Task rather than recursing on the stack.
fun spawner() -> Task![i64] {
    return cor fact(3);
}

// Mutable pointer, `@[cell]`, and handle arguments can change between calls.
fun spin_atomic(a: *sync.Atomic![bool]) -> i64 {
    if a.load() { return spin_atomic(a); }
    return 0;
}

fun spin_cell(c: *core.Cell![i64]) -> i64 {
    if c.get() == 0 { return spin_cell(c); }
    return c.get();
}

fun spin_instant(start: time.Instant) -> i64 {
    if start.elapsed() < time.millis(1) { return spin_instant(start); }
    return 1;
}

// Impure condition may return different values across calls.
fun ready() -> bool { return false; }
fun wait_ready(n: i64) -> i64 {
    if ready() { return wait_ready(n); }
    return n;
}

// Constant switch is not guaranteed reachable.
fun debug_branch(n: i64) -> i64 {
    if DEBUG { return debug_branch(n); }
    return n;
}

fun main() {
    println(fact(5));
    println(is_even(4));
    println(guard_short_circuit(3));
    if DEBUG {
        _ = die_or_loop(true);
        _ = exit_or_loop(true);
        _ = retry_with_try(2);
        const ch = Chan![i64]();
        server_loop(ch);
    }
    const t = spawner();
    println(wait t);
    const a = sync.Atomic![bool](initial: false);
    const c = core.Cell![i64](1);
    println(spin_atomic(a.&) + spin_cell(c.&) + spin_instant(time.Instant.now()));
    println(wait_ready(7) + debug_branch(8));
}
