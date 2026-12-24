//@ rule: type.size
fun grow![T: Copy](x: T, n: i64) { if n > 0 { grow(Option![T].Some(x), n - 1); } } //~ S0021
fun main() { grow(1, 3); }
