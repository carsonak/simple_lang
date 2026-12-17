import std.core;
import std.env;
import std.io;
import std.sync;

struct WorkItem {
    id: i64;
    rounds: i64;
}

fun parse_i64_or(s: str, fallback: i64) -> i64 {
    return i64.parse(s).unwrap_or(fallback);
}

fun main() -> Result![(), io.IoError] {
    const args = env.args();
    const num_tasks = if args.len() > 1 { yield parse_i64_or(args[1], 10_000); } else { yield 10_000; };
    const concurrency = if args.len() > 2 { yield parse_i64_or(args[2], 64); } else { yield 64; };

    var jobs_ch: Chan![WorkItem] = Chan![WorkItem](cap: 256);
    var results_ch: Chan![(i64, u64)] = Chan![(i64, u64)](cap: 256);

    var sem = sync.Semaphore(concurrency);
    var wg = sync.WaitGroup();
    var checksum = sync.Atomic![u64]();

    // Nested named function capturing `checksum` and `sem`
    fun run_worker[sem, wg, checksum](item: WorkItem, out: *mut Chan![(i64, u64)]) {
        sem.acquire();
        var acc: u64 = (item.id as u64) * 0x9E37_79B9_7F4A_7C15;
        for var i: i64; i < item.rounds; i += 1 {
            acc = (acc ^ (acc >> 13)) * 0xBF58_476D_1CE4_E5B9;
        }
        checksum.fetch_add(acc);
        out <- (item.id, acc);
        sem.release();
        wg.done();
    }

    // Producer coroutine
    const producer = cor fun[num_tasks, jobs_ch]() {
        for var i: i64; i < num_tasks; i += 1 {
            jobs_ch <- WorkItem.{ id: i, rounds: 16 };
        }
        jobs_ch.close();
    }();

    // Dispatcher coroutine using `select` (without `=>`) and returning a summary tuple via Task![T]
    const dispatcher = cor fun[jobs_ch, results_ch, wg]() -> i64 {
        var dispatched: i64;
        for {
            select {
                item <- jobs_ch {
                    wg.add(1);
                    dispatched += 1;
                    cor run_worker(item, results_ch.&mut);
                }
                _ {
                    if jobs_ch.is_closed() {
                        break;
                    }
                    yield;
                }
            }
        }
        wg.wait();
        results_ch.close();
        return dispatched;
    }();

    var received: i64;
    var xor_fold: u64;
    for pair <- results_ch {
        const (id, h) = pair;
        xor_fold ^= h ^ (id as u64);
        received += 1;
    }

    wait producer;
    const dispatched = wait dispatcher;
    println(f"bench_coro dispatched={dispatched} tasks={received} checksum={checksum.load():x} xor={xor_fold:x}");
    return Result.Ok(());
}
