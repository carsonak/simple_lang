/// Integer arithmetic in a loop, each step of which needs the one before.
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

fun mix(rounds: i64) -> u64 {
    var acc: u64 = 88172645463325252;
    for i <- 0..rounds { acc = (acc ^ (acc >> 13)) * 0xBF58_476D_1CE4_E5B9 + (i as u64); }
    return acc;
}

fun main() { println(f"{mix(size(500_000_000))}"); }
