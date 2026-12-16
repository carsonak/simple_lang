//@ rule: trap.task
//@ trap: RT0008
fun work(n: i64) -> String { return f"{n}"; }
fun main() {
    const t = cor work(4);
    println(f"{wait t}");
    println(f"{wait t}");
}
