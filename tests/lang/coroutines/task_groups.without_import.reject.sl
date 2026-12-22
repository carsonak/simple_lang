//@ rule: coroutine.group
fun one() -> i64 { return 1; }
fun main() {
    const t = cor one();
    println(Task.race(t)); //~ S0030
}
