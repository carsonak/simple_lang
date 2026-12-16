//@ rule: number.methods
fun f(a: u8, b: i64, c: f64, d: bigint) {
    _ = a.checked_add(b);       //~ S0010
    _ = a.checked_add();        //~ S0016
    _ = a.wrapping_neg(a);      //~ S0016
    _ = a.checked_as();         //~ S0009
    _ = a.checked_add![u8](a);  //~ S0009
    _ = a.checked_as![f64]();   //~ S0034
    _ = a.checked_pow(a);       //~ S0030
    _ = c.checked_add(c);       //~ S0030
    _ = d.wrapping_add(d);      //~ S0030
    const x: u8 = a.checked_add(1); //~ S0010
}
