/// Two tasks exchanging integers back and forth over two unbuffered channels.
import std.env;

/// The size on the command line, or `usual`.
fun size(usual: i64) -> i64 {
    return match env.arg(1) {
        Option.Some(text) => i64.from_str(text as str).unwrap_or(usual),
        Option.None => usual,
    };
}

fun ponger(ping: Chan![i64], pong: Chan![i64], n: i64) {
    for _ <- 0..n {
        const v = <-ping;
        pong <- v + 1;
    }
}

fun main() {
    const n = size(1_000_000);
    const ping = Chan![i64]();
    const pong = Chan![i64]();
    const peer = cor ponger(ping.dup(), pong.dup(), n);
    var total = 0;
    for i <- 0..n {
        ping <- i;
        total += <-pong;
    }
    wait peer;
    println(f"{total}");
}
