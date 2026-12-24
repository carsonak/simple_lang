//@ rule: type.c_types
import std.c;
fun long(number: i64) -> c.Long { return number as c.Long; }
fun main() { _ = long(1); }
