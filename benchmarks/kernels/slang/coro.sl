/// Bounded worker pool: producer -> dispatcher (select) -> semaphore-limited workers -> collector.
import std.env;
import std.sync;

struct WorkItem {
    id: i64;
    rounds: i64;
}

/// The size on the command line, or `usual`.
fun size(usual: i64) -> i64 {
    return match env.arg(1) {
        Option.Some(text) => i64.from_str(text as str).unwrap_or(usual),
        Option.None => usual,
    };
}

fun run_worker(item: WorkItem, out: Chan![(i64, u64)], sem: sync.Arc![sync.Semaphore],
               wg: sync.Arc![sync.WaitGroup], checksum: sync.Arc![sync.Atomic![u64]]) {
    sem.acquire();
    var acc: u64 = (item.id as u64).wrapping_mul(0x9E37_79B9_7F4A_7C15);
    for _ <- 0..item.rounds {
        acc = (acc ^ (acc >> 13)).wrapping_mul(0xBF58_476D_1CE4_E5B9);
    }
    _ = checksum.fetch_add(acc);
    out <- (item.id, acc);
    sem.release();
    wg.done();
}

fun produce(jobs: Chan![WorkItem], num_tasks: i64) {
    for i <- 0..num_tasks {
        jobs <- WorkItem.{ id: i, rounds: 16 };
    }
    jobs.close();
}

fun dispatch(jobs: Chan![WorkItem], results: Chan![(i64, u64)], sem: sync.Arc![sync.Semaphore],
             wg: sync.Arc![sync.WaitGroup], checksum: sync.Arc![sync.Atomic![u64]]) -> i64 {
    var dispatched = 0;
    for {
        var done = false;
        select {
            const item, ok <- jobs {
                if not ok {
                    done = true;
                } else {
                    wg.add(1);
                    dispatched += 1;
                    cor run_worker(item, results.dup(), sem.dup(), wg.dup(), checksum.dup());
                }
            }
        }
        if done { break; }
    }
    wg.wait();
    results.close();
    return dispatched;
}

fun main() {
    const num_tasks = size(10_000);
    const concurrency: i64 = 64;

    const jobs_ch = Chan![WorkItem](cap: 256);
    const results_ch = Chan![(i64, u64)](cap: 256);
    const sem = sync.Arc(sync.Semaphore(concurrency));
    const wg = sync.Arc(sync.WaitGroup());
    const checksum = sync.Arc(sync.Atomic![u64]());

    const producer = cor produce(jobs_ch.dup(), num_tasks);
    const dispatcher = cor dispatch(jobs_ch, results_ch.dup(), sem.dup(), wg.dup(), checksum.dup());

    var received = 0;
    var xor_fold: u64 = 0;
    for pair <- results_ch {
        const (id, h) = pair;
        xor_fold ^= h ^ (id as u64);
        received += 1;
    }

    wait producer;
    const dispatched = wait dispatcher;
    println(f"coro dispatched={dispatched} tasks={received} checksum={checksum.load():x} xor={xor_fold:x}");
}
