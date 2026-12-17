//@ rule: trap.stack
//@ trap: RT0017
@[noinline]
fun fill(a: []mut i64, n: i64) { a[n % 64] = n; }
// Large enough to fill the stack within the 65536 calls that --race can follow.
fun deep(n: i64) -> i64 {
    if n < 0 { return 0; }
    var a: [64]i64;
    fill(a[..], n);
    return a[n % 64] + deep(n + 1) * 3;
}
fun main() {
    const t = cor deep(1);
    println(f"{wait t}");
}
