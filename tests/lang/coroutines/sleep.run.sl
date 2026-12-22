//@ rule: coroutine.value
//@ matrix: workers=1,2,4 monitor=on,off
import std.core;
import std.time;

fun report(ch: Chan![i64], after: i64) {
    time.sleep(time.millis(after));
    ch <- after;
}
struct Loud { drop_text: str;
    pub fun drop(self: *mut Self) { println(self.drop_text); }
}
fun sleep_long(begun: Chan![i64]) {
    const _loud = Loud.{ drop_text: "cancelled" };
    begun <- 1;
    time.sleep(time.hours(1));
    println("never");
}
// Not started with `cor`, and in no coroutine that could wait: the thread itself sleeps.
fun plain(f: fun()) { f(); }

fun main() {
    const start = time.Instant.now();
    const ch = Chan![i64]();
    // Far enough apart for a busy machine
    cor report(ch.dup(), 300);
    cor report(ch.dup(), 150);
    cor report(ch.dup(), 1);
    println(f"{<-ch} {<-ch} {<-ch}");
    assert(start.elapsed() >= time.millis(300));

    // A task that is cancelled before it begins never runs, so wait until it has.
    const begun = Chan![i64]();
    const long = cor sleep_long(begun.dup());
    _ = <-begun;
    long.cancel();
    time.sleep(time.millis(-5));
    plain(fun[]() { time.sleep(time.millis(1)); });
    assert(start.elapsed() < time.minutes(5));
    println("done");
}
