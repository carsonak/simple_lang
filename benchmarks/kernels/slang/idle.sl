/// Many tasks parked simultaneously waiting for one channel to close; measures peak RSS.
import std.collections;
import std.env;
import std.sync;

/// The size on the command line, or `usual`.
fun size(usual: i64) -> i64 {
    return match env.arg(1) {
        Option.Some(text) => i64.from_str(text as str).unwrap_or(usual),
        Option.None => usual,
    };
}

fun waiter(gate: Chan![i64], started: *sync.Atomic![i64]) {
    _ = started.fetch_add(1);
    for _ <- gate {}
}

fun main() {
    const n = size(1_000_000);
    const gate = Chan![i64]();
    const started = sync.Atomic![i64]();
    var tasks = collections.Vec![Task![()]](cap: n as usize);
    for _ <- 0..n {
        tasks.push(cor waiter(gate.dup(), started.&));
    }
    for started.load() < n {
        yield;
    }
    yield;
    gate.close();
    for task <- move tasks {
        wait task;
    }
    println("ok");
}
