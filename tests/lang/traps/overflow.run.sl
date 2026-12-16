//@ rule: trap.overflow
// The largest results that fit, and the operators that are never checked.
fun add(a: u8, b: u8) -> u8 { return a + b; }
fun sub(a: usize, b: usize) -> usize { return a - b; }
fun mul(a: i128, b: i128) -> i128 { return a * b; }
fun neg(a: i64) -> i64 { return -a; }
fun div(a: i64, b: i64) -> i64 { return a / b; }
fun rem(a: i64, b: i64) -> i64 { return a % b; }
fun shl(a: i8, b: i8) -> i8 { return a << b; }
fun both![T: Numeric](a: T, b: T) -> T { return a + b; }
fun main() {
    println(f"{add(250, 5)} {sub(1, 1)} {mul(85070591730234615865843651857942052863, 2)}");
    println(f"{neg(9223372036854775807)} {div(-9223372036854775807, -1)} {rem(-9223372036854775808, -1)}");
    println(f"{shl(127, 1)} {both(1 << 64 as bigint, 1)} {both(126 as i8, 1 as i8)} {300 as u8}");
}
