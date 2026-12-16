//@ rule: name.known
struct P { x: i64; }
fun f(p: P) {
    missing();  //~ S0006
    const a: Nope = 1; //~ S0006
    const b: *Nope = 1; //~ S0006
    const c: (i64, [2][]Nope) = 1; //~ S0006
    const d: fun(i64) -> Nope = 1; //~ S0006
    const e: Option![Nope] = 1; //~ S0006
    p.f();      //~ S0030
    _ = p.y;    //~ S0030
}
