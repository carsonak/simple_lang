//@ rule: coroutine.wait
//@ matrix: workers=1,2,4 monitor=on,off
import std.time;

fun after(delay: time.Duration, value: i64) -> i64 { time.sleep(delay); return value; }
fun when_told(go: Chan![i64], value: i64) -> i64 { _ = <-go; return value; }
fun add_later(total: *mut i64) { time.sleep(time.millis(20)); total.* += 1; }
struct Loud { text: str;
    pub fun drop(self: *mut Self) { println(self.text); }
}
/// Says when it has begun: a task that is cancelled before never runs.
fun forever(begun: Chan![i64]) {
    const _loud = Loud.{ text: "cancelled" };
    begun <- 1;
    time.sleep(time.hours(1));
}
fun wait_for_forever(begun: Chan![i64]) {
    const t = cor forever(move begun);
    _ = t.wait_timeout(time.hours(1));
    println("never");
}
// Not started with `cor`, and in no coroutine that could wait: the thread itself waits.
fun plain(f: fun()) { f(); }

fun main() {
    const quick = cor after(time.millis(1), 5);
    match quick.wait_timeout(time.minutes(5)) {
        Result.Ok(v) => println(f"in time: {v}"),
        Result.Err(_) => println("too late"),
    };

    // The task goes on after the limit and can be waited for again. It waits for a message
    // and not for the time, since a machine may stop for longer than any short limit.
    const start = time.Instant.now();
    const go = Chan![i64](cap: 1);
    const slow = cor when_told(go.dup(), 6);
    match slow.wait_timeout(time.millis(5)) {
        Result.Ok(_) => println("too early"),
        Result.Err(t) => {
            assert(start.elapsed() >= time.millis(5));
            go <- 1;
            println(f"goes on: {wait t}");
        },
    };

    // Without a result, and with a reference, which ends with the task.
    var total = 0;
    var adding = cor add_later(total.&mut);
    for {
        match adding.wait_timeout(time.millis(1)) {
            Result.Ok(_) => { break; },
            Result.Err(t) => { adding = move t; },
        };
    }
    println(total);

    // Only looks. The task that is left over is cancelled at the end of the statement.
    const begun = Chan![i64]();
    const never = cor forever(begun.dup());
    _ = <-begun;
    println(never.wait_timeout(time.seconds(0)).is_err());

    // Cancelled while it waits with a limit.
    const waiting = cor wait_for_forever(begun.dup());
    _ = <-begun;
    waiting.cancel();

    plain(fun[]() {
        const t = cor after(time.millis(1), 7);
        println(t.wait_timeout(time.minutes(5)).is_ok());
    });
    assert(start.elapsed() < time.minutes(5));
}
