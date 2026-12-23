//@ rule: coroutine.wait
fun g() -> i64 { return 3; }
fun main() {
    const t = cor g();
    _ = t.wait_timeout(5); //~ S0030
}
