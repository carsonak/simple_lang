/// Sends integers from one task to another through a channel of 256.
import std.core;
import std.env;

/// The size on the command line, or `usual`.
fun size(usual: i64) -> i64 {
    return match env.arg(1) {
        core.Option.Some(text) => {
            var n = 0;
            for digit <- text.as_bytes() { n = n * 10 + (digit - 48) as i64; }
            yield n;
        }
        core.Option.None => usual,
    };
}

fun send(to: Chan![i64], n: i64) {
    for i <- 0..n { to <- i; }
}

fun main() {
    const n = size(3_000_000);
    const channel = Chan![i64](256);
    const sender = cor send(channel, n);
    var total = 0;
    for _ <- 0..n { total += <-channel; }
    wait sender;
    println(f"{total}");
}
