//@ rule: coroutine.fair
//@ matrix: workers=1,2,4 monitor=on,off
import std.collections;
import std.io;
import std.time;

// Far more than a pipe holds, so both ends have to wait again and again.
const TOTAL: usize = 1000000;

fun write_all(to: io.PipeWriter) {
    var out = move to;
    const block: [1000]u8 = [7; 1000];
    var left = TOTAL;
    for left > 0 {
        const n = out.write(block[..]).unwrap_or(0);
        assert(n > 0);
        left -= n;
    }
}
fun read_all(from: io.PipeReader) -> i64 {
    var input = move from;
    var buf: [777]u8 = [0; 777];
    var sum = 0;
    for {
        const n = input.read(buf[..]).unwrap_or(0);
        if n == 0 { return sum; }
        for b <- buf[0..n] { sum += b as i64; }
    }
}
fun read_forever(from: io.PipeReader) {
    var input = move from;
    var buf: [8]u8 = [0; 8];
    _ = input.read(buf[..]);
    println("never");
}

fun main() -> Result![(), io.IoError] {
    var tasks = collections.Vec![Task![i64]]();
    for _ <- 0..8 {
        const (reader, writer) = io.pipe()?;
        cor write_all(move writer);
        tasks.push(cor read_all(move reader));
    }
    var sum = 0;
    for t <- move tasks { sum += wait t; }
    println(sum);

    // Cancelled while it waits
    const (silent, _writer) = io.pipe()?;
    const t = cor read_forever(move silent);
    time.sleep(time.millis(1));
    t.cancel();

    // Nobody reads any more
    const (gone, writer) = io.pipe()?;
    { const _closed = move gone; }
    var out = move writer;
    println(out.write("x" as []u8).is_err());
    return Result![(), io.IoError].Ok(());
}
