//@ rule: trap.panic
fun f(n: i64) -> i64 { //~ S0032
    if n > 0 { return n; }
    assert(n > 0); // may return
}
fun g() { panic(3); } //~ S0010
fun h() { panic(); } //~ S0016
