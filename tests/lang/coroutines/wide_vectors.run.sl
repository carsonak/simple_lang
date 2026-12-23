//@ rule: simd.type
// Vectors wider than 16 bytes in arguments, results, channels, and in frames across a wait.
import std.collections;

type Wide = Simd![u64, 8];

fun add_received(start: Wide, ch: Chan![Wide]) -> Wide {
    var sum = start;
    for _ <- 0..3 { sum = sum + <-ch; }
    return sum;
}

fun send(value: Wide, ch: Chan![Wide]) {
    for _ <- 0..3 { ch <- value; }
}

fun main() {
    // Many at once, so that their frames start at different addresses.
    var tasks: collections.Vec![Task![Wide]];
    for i <- 0..9 {
        const ch = Chan![Wide](cap: 1);
        tasks.push(cor add_received(Wide.splat(i as u64), ch));
        (cor send(Wide.splat(1), ch)).detach();
    }
    var total: u64 = 0;
    for t <- move tasks { total += (wait t).reduce_add(); }
    println(f"{total}");
}
