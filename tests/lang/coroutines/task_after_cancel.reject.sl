//@ rule: coroutine.wait
fun work(n: i64) -> i64 { return n; }
fun main() {
    const t = cor work(4);
    t.cancel();
    _ = wait t; //~ S0012
}
