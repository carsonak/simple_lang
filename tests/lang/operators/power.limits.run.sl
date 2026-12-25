//@ rule: trap.overflow
// The largest powers that fit are no overflow, and equal those of 'bigint'.
fun power(a: i64, b: i64) -> i64 { return a ** b; }
fun main() {
    const largest = [(2, 62), (-2, 63), (3, 39), (10, 18), (-7, 22), (3037000499, 2), (1, 1000), (-1, 1001), (0, 64)];
    for pair <- largest {
        var exact: bigint = 1 as bigint;
        for _ <- 0..pair.1 { exact *= pair.0 as bigint; }
        const n = power(pair.0, pair.1);
        println(f"{pair.0} ** {pair.1} = {n} {n as bigint == exact}");
    }
}
