//@ rule: warn.unused_build
//@ flags: --deny-warnings
fun double(n: i64) -> i64 { return n * 2; }
fun triple(n: i64) -> i64 { return n * 3; } //~ W0006
fun main() { println(double(4)); }
