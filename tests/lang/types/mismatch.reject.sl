//@ rule: type.mismatch
fun take(a: i32) {}
struct P { x: i64; }
fun f(wide: i64, b: bool) {
    const a: i32 = wide;       //~ S0010
    take(wide);                //~ S0010
    const p = P.{ x: b };      //~ S0010
    var c = 1;
    c = b;                     //~ S0010
}
