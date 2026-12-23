//@ rule: coroutine.deadlock
//@ matrix: workers=1,2,4 monitor=on,off
import std.io;
import std.sync;
import std.time;

// All of these have somebody who can still wake the others.
fun send_later(ch: Chan![i64]) { time.sleep(time.millis(5)); ch <- 1; }
fun write_later(to: io.PipeWriter) {
    var out = move to;
    time.sleep(time.millis(5));
    _ = out.write("x" as []u8);
}
fun read_and_send(from: io.PipeReader, ch: Chan![i64]) {
    var input = move from;
    var buf: [8]u8 = [0; 8];
    ch <- input.read(buf[..]).unwrap_or(0) as i64;
}
fun add(a: *sync.Mutex![i64], b: *sync.Mutex![i64], times: i64) {
    for _ <- 0..times {
        var first = a.lock();
        var second = b.lock(); // everywhere in this order
        first.* += 1; second.* += 1;
    }
}
fun main() -> Result![(), io.IoError] {
    const ch = Chan![i64]();
    cor send_later(ch.dup());
    println(<-ch);
    const (reader, writer) = io.pipe()?;
    cor read_and_send(move reader, ch.dup());
    cor write_later(move writer);
    println(<-ch);

    const a = sync.Mutex(0); const b = sync.Mutex(0);
    const one = cor add(a.&, b.&, 500); const two = cor add(a.&, b.&, 500);
    wait one; wait two;
    println(a.lock().*);
    return Result![(), io.IoError].Ok(());
}
