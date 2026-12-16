//@ rule: syntax.declaration
import std.core;
const A = 1;
type Small = i8;
struct S { a: i64; }
enum E { X, Y }
interface I { fun f(self: *Self) -> i64; }
fun main() {}
