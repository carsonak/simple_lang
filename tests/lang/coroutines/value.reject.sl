//@ rule: coroutine.value
fun f(n: i64) {
    _ = wait n; //~ S0013
    _ = <-n;    //~ S0013
    n <- 1;     //~ S0013
}
