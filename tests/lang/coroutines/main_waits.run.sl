//@ rule: coroutine.main
//@ timeout: 20
//@ matrix: workers=1,2,4 monitor=on,off
import std.sync;
import std.time;

// Whatever `main` waits for, its thread runs others meanwhile. With one worker nobody
// else could do what `main` waits for.
fun give(ch: Chan![i64]) { ch <- 1; }
fun take(ch: Chan![i64]) { yield; _ = <-ch; }
fun release(s: *sync.Semaphore) { yield; s.release(); }
fun finish(wg: *sync.WaitGroup) { yield; wg.done(); }
fun answer() -> i64 { yield; return 7; }

fun main() {
    println(wait cor answer());

    const ch = Chan![i64]();
    cor give(ch.dup());
    println(<-ch);
    cor take(ch.dup());
    ch <- 2;
    println("sent");

    cor give(ch.dup());
    select {
        const v <- ch { println(v + 2); }
    }

    const s = sync.Semaphore(0);
    const releasing = cor release(s.&);
    s.acquire();
    println("acquired");
    wait releasing;

    const wg = sync.WaitGroup();
    wg.add(1);
    const finishing = cor finish(wg.&);
    wg.wait();
    println("done");
    wait finishing;

    match (cor answer()).wait_timeout(time.seconds(10)) {
        Result.Ok(v) => println(v),
        Result.Err(_) => println("late"),
    }
}
