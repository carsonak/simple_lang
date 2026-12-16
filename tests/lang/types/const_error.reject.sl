//@ rule: const.value
fun size() -> i64 { return 4; }
const A = size(); //~ S0003
// Using a constant that has an error is not another one.
const B = A * 2;
const C = [A, B];
fun f(a: [B]u8) -> i64 { return A + B; }
