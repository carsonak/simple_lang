//@ rule: type.literal
fun f() {
    const a: u8 = 256;  //~ S0004
    const b: u8 = -1;   //~ S0004
    const c: i1 = 1;    //~ S0004
    const d: i64 = 9223372036854775808; //~ S0004
}
