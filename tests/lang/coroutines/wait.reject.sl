//@ rule: coroutine.wait
fun g() -> i64 { return 3; }
fun f() {
    const t = cor g();
    _ = t.wait();  //~ S0030
}
fun h() {
    const t = cor g();
    t.join();      //~ S0030
}
