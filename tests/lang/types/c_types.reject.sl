//@ rule: type.c_types
//@ flags: --target=i686-linux-gnu
import std.c;
// Here a long has 32 bits.
fun long(number: i64) -> c.Long { return number; } //~ S0010
fun main() { _ = long(1); }
