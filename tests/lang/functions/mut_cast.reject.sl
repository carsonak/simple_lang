//@ rule: unsafe.raw
fun safe(p: *i64) {
    const w = p as *mut i64;   //~ S0066
}
@[unsafe]
fun unsafe_too(p: *i64) {
    const w = p as *mut i64;   //~ S0066
    const b = p as *mut u8;    //~ S0066
}
