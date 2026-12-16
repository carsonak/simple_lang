//@ rule: unsafe.raw
extern "C" fun abs(x: i32) -> i32;
fun f(p: *i64, n: usize) {
    _ = abs(1);               //~ S0038
    _ = ptr_read![i64](p);    //~ S0038
    const q = n as *i64;      //~ S0038
    const r = p as *u8;       //~ S0038
    const s = p as *mut i64;  //~ S0038
}
