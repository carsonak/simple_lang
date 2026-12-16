//@ rule: expr.operands
struct P { x: i64; }
fun f(a: i32, b: i64, p: P, s: str) {
    const c = a + b;    //~ S0028
    const d = p == p;   //~ S0028
    const e = s + s;    //~ S0028
    const g = not a;    //~ S0010
}
