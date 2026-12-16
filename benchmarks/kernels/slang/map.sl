/// Fills a hash map with integers and looks each of them up.
import std.collections;
import std.env;

/// The size on the command line, or `usual`.
fun size(usual: i64) -> i64 {
    return match env.arg(1) {
        Option.Some(text) => {
            var n = 0;
            for digit <- text.as_bytes() { n = n * 10 + (digit - 48) as i64; }
            yield n;
        }
        Option.None => usual,
    };
}

fun main() {
    const n = size(2_000_000);
    var map: collections.HashMap![i64, i64];
    for i <- 0..n { _ = map.insert(i * 7919, i); }
    var total = 0;
    for i <- 0..n {
        total += match map.get(i * 7919) {
            Option.Some(value) => value.*,
            Option.None => 0,
        };
    }
    println(f"{total}");
}
