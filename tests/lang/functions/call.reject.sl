//@ rule: fun.call
fun f(a: i64, b: i64 = 2) -> i64 { return a + b; }
fun g() {
    _ = f();        //~ S0016
    _ = f(1, 2, 3); //~ S0016
    const n = 1;
    n();            //~ S0013
}
