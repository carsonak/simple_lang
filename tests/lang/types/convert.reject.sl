//@ rule: expr.convert
struct P { x: i64; }
fun f(p: P, s: str) {
    const a = p as i64; //~ S0034
    const b = s as i64; //~ S0034
    const c = 1 as P;   //~ S0034
}
