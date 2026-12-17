//@ rule: generic.length
const NEGATIVE = -1;
const TEXT = "a";

struct Box![T] { v: T; }
fun same![N: usize](a: [N]i64, b: [N]i64) -> usize { return N; }
fun zeros![N: usize]() -> [N]i64 { return [0; N]; }
fun one![T](v: T) -> T { return move v; }
fun signed![N: i64](a: i64) {} //~ S0008
fun as_type![N: usize](a: N) {} //~ S0008
fun fixed![N: usize]() -> [N]i64 { return [1, 2]; } //~ S0010
fun computed![N: usize]() -> [N + 1]i64 { return zeros![N](); } //~ S0007
fun changed![N: usize]() { N = 3; } //~ S0005

fun main() {
    _ = same([1, 2], [1, 2, 3]); //~ S0010
    _ = zeros(); //~ S0022
    _ = zeros![i64](); //~ S0008
    _ = zeros![NEGATIVE](); //~ S0007
    _ = zeros![TEXT](); //~ S0007
    _ = zeros![4294967296](); //~ S0007
    _ = one![3](1); //~ S0008
    const b: Box![4] = Box![i64].{ v: 4 }; //~ S0008
    const c: Chan![3] = Chan![i64](); //~ S0008
}
