//@ rule: trap.shift
fun shl(a: bigint, n: bigint) -> bigint { return a << n; }
fun shr(a: i64, n: i64) -> i64 { return a >> n; }
fun main() { println(f"{shl(1, 70)} {shr(-8, 100)} {shr(8, -1)}"); }
