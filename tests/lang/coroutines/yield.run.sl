//@ rule: coroutine.wait
//@ matrix: workers=1,2,4,64 monitor=on,off
//@ matrix: workers=1 seed=1,2,3
fun work(n: i64) -> i64 {
    yield;
    return n + 1;
}
fun main() {
    const t = cor work(41);
    yield;
    println(wait t);
}
