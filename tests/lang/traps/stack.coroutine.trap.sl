//@ rule: trap.stack
//@ trap: RT0017
fun deep(n: i64) -> i64 { if n < 0 { return 0; } return 1 + deep(n + 1) * 3; }
fun main() {
    const t = cor deep(1);
    println(f"{wait t}");
}
