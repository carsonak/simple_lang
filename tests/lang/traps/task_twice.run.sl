//@ rule: trap.task
fun work(n: i64) -> i64 { return n * 2; }
fun main() {
    const t = cor work(4);
    println(f"{wait t}");
}
