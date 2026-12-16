//@ rule: trap.stack
fun deep(n: i64) -> i64 { if n == 0 { return 0; } return 1 + deep(n - 1); }
fun main() {
    var some: [10000]i64;
    some[9999] = deep(1000);
    const t = cor deep(1000);
    println(f"{some[9999] + (wait t)}");
}
