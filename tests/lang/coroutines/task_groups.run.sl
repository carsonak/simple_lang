//@ rule: coroutine.group
//@ matrix: workers=1,2,4 monitor=on,off
import std.collections;
import std.time;

fun after(delay: i64, value: i64) -> i64 { time.sleep(time.millis(delay)); return value; }
fun text(delay: i64) -> String { time.sleep(time.millis(delay)); return f"after {delay}"; }
fun note(delay: i64) { time.sleep(time.millis(delay)); }

struct Slow { name: str;
    pub fun drop(self: *mut Self) { time.sleep(time.millis(100)); println(f"{self.name} ended"); }
}
/// Says when it has begun: a task that is cancelled before never runs.
fun forever(name: str, begun: Chan![i64]) -> i64 {
    const _slow = Slow.{ name: name };
    begun <- 1;
    for { time.sleep(time.hours(1)); }
}
fun when_begun(begun: Chan![i64], count: i64) -> i64 {
    for _ <- 0..count { _ = <-begun; }
    return 8;
}
fun race_forever(begun: Chan![i64]) {
    var tasks = collections.Vec![Task![i64]]();
    tasks.push(cor forever("inner", move begun));
    println(Task.race(move tasks));
}

fun main() {
    // In the order of the tasks, not of their ends.
    var tasks = collections.Vec![Task![i64]]();
    for i <- 0..5 { tasks.push(cor after(20 - i * 4, i)); }
    for r <- Task.all(move tasks) { print(f"{r} "); }
    println("");
    println(Task.all(collections.Vec![Task![i64]]()).len());

    // Results with a destructor: those that nobody takes are destroyed.
    println(Task.race(collections.Vec![Task![String]].from([cor text(50000), cor text(1), cor text(40000)]))[..]);
    var strings = collections.Vec![Task![String]]();
    strings.push(cor text(2));
    strings.push(cor text(1));
    for s <- Task.all(move strings) { println(s[..]); }

    // All are ready at once.
    var ready = collections.Vec![Task![i64]]();
    for _ <- 0..100 { ready.push(cor after(0, 7)); }
    println(Task.race(move ready));

    // The others have ended when it returns, and they end side by side.
    var slow = collections.Vec![Task![i64]]();
    const begun = Chan![i64]();
    for _ <- 0..20 { slow.push(cor forever("one", begun.dup())); }
    slow.push(cor when_begun(begun.dup(), 20));
    const start = time.Instant.now();
    println(Task.race(move slow));
    println(start.elapsed() < time.millis(1500));

    // Without results.
    var plain = collections.Vec![Task![()]]();
    plain.push(cor note(3));
    plain.push(cor note(1));
    _ = Task.all(move plain);
    _ = Task.race(collections.Vec![Task![()]].from([cor note(1), cor note(60000)]));

    // Cancelled itself, it leaves nothing behind.
    const outer = cor race_forever(begun.dup());
    _ = <-begun;
    outer.cancel();
    println("end");
}
