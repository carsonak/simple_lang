//@ rule: number.bits
fun f(a: u8, c: f64, d: bigint) {
    _ = a.trailing_zeros(a);    //~ S0016
    _ = c.count_ones();         //~ S0030
    _ = d.leading_zeros();      //~ S0030
}
