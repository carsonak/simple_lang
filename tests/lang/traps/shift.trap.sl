//@ rule: trap.shift
//@ trap: RT0005
fun shl(a: bigint, n: bigint) -> bigint { return a << n; }
fun main() { println(f"{shl(1, -1)}"); }
