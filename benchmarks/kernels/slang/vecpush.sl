/// Grows a list of a million integers, again and again.
import std.collections;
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

fun main() {
    var total: usize = 0;
    for _ <- 0..size(100) {
        var values: collections.Vec![i64];
        for i <- 0..1_000_000 { values.push(i); }
        total += values.len();
    }
    println(f"{total}");
}
