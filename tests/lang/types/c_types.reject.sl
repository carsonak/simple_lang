//@ rule: type.c_types
//@ flags: --target=aarch64-linux-gnu
import std.c;
// On Linux for ARM a plain char has no sign.
fun letter(number: i8) -> c.Char { return number; } //~ S0010
fun main() { _ = letter(1); }
