/// 100 tasks contending on one Mutex for short critical sections.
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

fun bump(counter: *sync.Mutex![i64], iters: i64) {
    for _ <- 0..iters {
        var guard = counter.lock();
        guard.* += 1;
    }
}

fun main() {
    const n = size(1_000_000);
    const num_tasks: i64 = 100;
    const base = n / num_tasks;
    const rem = n % num_tasks;
    const counter = sync.Mutex(0);
    var tasks = collections.Vec![Task![()]]();
    for i <- 0..num_tasks {
        const iters = if i < rem { yield base + 1; } else { yield base; };
        tasks.push(cor bump(counter.&, iters));
    }
    for task <- move tasks {
        wait task;
    }
    println(f"{counter.lock().*}");
}
