//@ rule: flow.for_range
fun f(a: i64, b: i32, x: f64) {
    for i <- a..b {}    //~ S0010
    for i <- x..2.0 {}  //~ S0013
    for i <- a {}       //~ S0013
}
