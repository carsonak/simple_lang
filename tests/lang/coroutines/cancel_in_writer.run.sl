//@ rule: coroutine.cancel
//@ matrix: workers=1,4 level=0,2
// A task cancelled while its BufWriter waits at a full pipe: the destructor writes what is left,
// and nothing a second time.
import std.io;
import std.sync;
import std.time;

const LINES = 40_000; // more than a pipe holds

fun produce(to: io.PipeWriter, is_full: *sync.Atomic![bool]) -> Result![(), io.IoError] {
    var out = io.BufWriter(move to, cap: LINES as usize * 6);
    for i <- 0..LINES { out.write_str(f"{i:05}\n"[..])?; }
    is_full.store(true);
    return out.flush();
}

fun consume(from: io.PipeReader, may_start: Chan![()]) -> Result![i64, io.IoError] {
    <-may_start;
    var lines = io.BufReader(move from);
    var line = String();
    var count = 0;
    for lines.read_line(line.&mut)? {
        if line != f"{count:05}" { panic(f"line {count} is {line}"); }
        count += 1;
        line.clear();
    }
    return Result.Ok(count);
}

fun main() -> Result![(), io.IoError] {
    const (from, to) = io.pipe()?;
    const may_start = Chan![()](cap: 1);
    const is_full = sync.Atomic(initial: false);
    const reader = cor consume(move from, may_start);
    const writer = cor produce(move to, is_full.&);
    for not is_full.load() { time.sleep(time.millis(1)); }
    // It gets to the end of the pipe's space, and waits.
    match writer.wait_timeout(time.millis(20)) {
        Result.Ok(_) => panic("the pipe took everything"),
        Result.Err(late) => {
            may_start <- ();
            late.cancel();
        },
    }
    println((wait reader)? == LINES);
    return Result.Ok(());
}
