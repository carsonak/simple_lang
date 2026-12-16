/// Adds up a million integers, again and again, after changing one.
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

@[noinline]
fun sum(values: []i64) -> i64 {
    var total = 0;
    for value <- values { total += value; }
    return total;
}

fun main() {
    var values: collections.Vec![i64];
    for i <- 0..1_000_000 { values.push(i); }
    var total = 0;
    for round <- 0..size(1000) {
        // Otherwise the sum could be taken out of the loop, being always the same.
        values.set((round % 1000) as usize, round * 3);
        total += sum(values.as_slice()) ^ round;
    }
    println(f"{total}");
}
