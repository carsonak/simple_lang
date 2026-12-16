/// Sorts random integers with the sort of the standard library.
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
    var values: collections.Vec![i64];
    var x: u64 = 88172645463325252;
    for _ <- 0..size(50_000) {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        values.push((x >> 1) as i64);
    }
    collections.sort(values.&mut);
    var check: u64 = 0;
    for value <- values.as_slice() { check = check * 31 + (value as u64); }
    println(f"{check}");
}
