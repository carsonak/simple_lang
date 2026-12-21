//@ rule: coroutine.wait
fun work(n: i64) -> i64 {
    yield;
    return n + 1;
}
fun main() {
    const t = cor work(41);
    yield;
    println(wait t);
}
