//@ rule: coroutine.fair
//@ timeout: 20
//@ matrix: workers=1,4 level=0,2
import std.collections;
import std.time;

/// Goes on until it is cancelled, for all that matters here.
fun compute(rounds: i64) -> i64 {
    var sum = 0;
    for i <- 0..rounds { sum ^= i * i; }
    return sum;
}

/// As many tasks that compute as there may be workers do not keep a sleeper from going on. They get
/// 10 to 20 ms each before it; a busy machine may take longer.
fun main() {
    var tasks = collections.Vec![Task![i64]]();
    for _ <- 0..4 { tasks.push(cor compute(1 << 60)); }
    const start = time.Instant.now();
    for _ <- 0..3 { time.sleep(time.millis(10)); }
    println(start.elapsed() < time.millis(1500));
    for task <- move tasks { task.cancel(); }
}
