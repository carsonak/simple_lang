//@ rule: coroutine.value
fun f(n: i64, c: Chan![i64]) {
    _ = wait n; //~ S0013
    _ = <-n;    //~ S0013
    n <- 1;     //~ S0013
    select {
        const x <- n { }          //~ S0013
        const y, ok <- "text" { } //~ S0013
        n <- 1 { }                //~ S0013
        const z <- c { }
    }
}
