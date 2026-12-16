/// Adds numbers that get long: the Fibonacci numbers.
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
    var a: bigint = 0;
    var b: bigint = 1;
    for _ <- 0..size(100_000) {
        const next = a + b;
        a = b;
        b = next;
    }
    println(f"{b % 1_000_000_007}");
}
