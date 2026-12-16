/// Starts tasks one after the other and waits for the result of each.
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

fun double(i: i64) -> i64 { return i * 2; }

fun main() {
    var total = 0;
    for i <- 0..size(500_000) {
        const task = cor double(i);
        total += wait task;
    }
    println(f"{total}");
}
