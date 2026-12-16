//@ rule: type.immutable
struct P { x: i64; }
fun through(p: *P, xs: []i64) {
    p.x = 1;   //~ S0005
    xs[0] = 2; //~ S0005
}
fun parameter(p: P) { p.x = 1; } //~ S0005
fun f() {
    const p = P.{ x: 0 };
    p.x = 3;               //~ S0005
    const q = p.&mut;      //~ S0005
    const n = 1;
    n = 2;                 //~ S0005
}
