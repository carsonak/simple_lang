//@ rule: name.once
struct P { x: i64; x: i64; }       //~ S0001
enum E { A, A }                    //~ S0001
fun f(a: i64, a: i64) {}           //~ S0001
fun g() { const b = 1; var b = 2; } //~ S0001
