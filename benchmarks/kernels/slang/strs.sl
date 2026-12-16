/// Makes short texts with two numbers in them.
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
    for i <- 0..size(5_000_000) {
        const text = f"item-{i}-{i * 3}";
        total += text.len();
    }
    println(f"{total}");
}
