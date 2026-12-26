//@ rule: warn.endless_loop
//@ flags: --deny-warnings
import std.core;
import std.process;
import std.sync;
import std.time;

const RUN = false;

fun ready() -> bool { return true; }
fun bump(p: *mut i64) { p.* += 1; }

// Generic `TypeParamType` may be instantiated with a pointer or `@[cell]` type.
fun wait_generic![T: Copy + Eq](x: T, y: T) {
    for x == y {
        println("waiting");
    }
}

fun try_loop(n: i64) -> Result![i64, str] {
    for n < 10 {
        const v: Result![i64, str] = Result.Err("stop");
        _ = v?;
    }
    return Result.Ok(n);
}

fun main() {
    // Updated directly in body or 3-clause post.
    var i = 0;
    for i < 3 { i += 1; }
    for var j = 0; j < 3; j += 1 { println(j); }

    // Mutably lent in body.
    var k = 0;
    for k < 3 { bump(k.&mut); }

    // `@[cell]` interior mutability via `*Self` methods.
    const flag = sync.Atomic![bool](initial: true);
    for flag.load() { flag.store(false); }
    const cell = core.Cell![i64](0);
    for cell.get() < 2 { cell.set(cell.get() + 1); }

    // Method call and function call in condition.
    const start = time.Instant.now();
    for start.elapsed() < time.nanos(1) { }
    for not ready() { }

    // Pointer dereference in condition.
    var v = 5;
    const p = v.&;
    for p.* < 0 { }

    // Exited by break, return, yield, labeled continue, panic, process.exit, or `?`.
    const a = 0;
    for a < 10 { break; }
    const _y: i64 = :blk {
        for a < 10 { yield :blk 1; }
        yield 0;
    };
    :outer for _ <- 0..1 {
        for a < 10 { continue :outer; }
    }
    if RUN {
        for a < 10 { panic("stop"); }
        for a < 10 { process.exit(0); }
        for { }
    }
    for RUN { }
    _ = try_loop(0);
    wait_generic(1, 2);
}
