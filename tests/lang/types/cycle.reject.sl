//@ rule: const.cycle
const A: i64 = B + 1; //~ S0002
const B: i64 = A;
fun f() -> i64 { return A + B; }
