//@ rule: const.cycle
const A: i64 = B + 1;
const B: i64 = 2;
type T = U;
type U = i64;
fun f() -> T { return A; }
