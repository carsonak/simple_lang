/// Fan-out / fan-in: 1 producer, 100 workers, and 1 collector over bounded channels.
import std.collections;
import std.env;

/// The size on the command line, or `usual`.
fun size(usual: i64) -> i64 {
    return match env.arg(1) {
        Option.Some(text) => i64.from_str(text as str).unwrap_or(usual),
        Option.None => usual,
    };
}

fun produce(jobs: Chan![i64], n: i64) {
    for i <- 0..n {
        jobs <- i;
    }
    jobs.close();
}

fun worker(jobs: Chan![i64], results: Chan![i64]) {
    for v <- jobs {
        results <- v * 2 + 1;
    }
}

fun run_workers(jobs: Chan![i64], results: Chan![i64], count: i64) {
    var tasks = collections.Vec![Task![()]]();
    for _ <- 0..count {
        tasks.push(cor worker(jobs.dup(), results.dup()));
    }
    for task <- move tasks {
        wait task;
    }
    results.close();
}

fun main() {
    const n = size(1_000_000);
    const jobs = Chan![i64](cap: 256);
    const results = Chan![i64](cap: 256);
    const producer = cor produce(jobs.dup(), n);
    const pool = cor run_workers(jobs, results.dup(), 100);
    var total = 0;
    for v <- results {
        total += v;
    }
    wait producer;
    wait pool;
    println(f"{total}");
}
