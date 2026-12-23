//@ rule: coroutine.wait
fun work(n: i64) -> i64 { return n; }
fun main() {
    const t = cor work(4);
    println(wait t);
    println(wait t); //~ S0012
}
