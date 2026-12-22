//@ rule: coroutine.deadlock
//@ matrix: workers=1,4 monitor=on,off
import std.io;
import std.sync;
import std.time;

// No coroutine here either, but nobody waits for one.
fun main() -> Result![(), io.IoError] {
    const ch = Chan![i64](cap: 1);
    ch <- 1;
    println(<-ch);
    select {
        const v <- ch { println(v); }
        _ { println("nothing there"); }
    }
    const s = sync.Semaphore(1);
    s.acquire(); s.release(); s.acquire();
    const wg = sync.WaitGroup();
    wg.add(1); wg.done(); wg.wait();
    println(sync.Mutex(2).lock().*);
    time.sleep(time.millis(5));
    var (reader, writer) = io.pipe()?;
    _ = writer.write("ab" as []u8)?;
    var buf: [8]u8 = [0; 8];
    println(reader.read(buf[..])?);
    return Result.Ok(());
}
