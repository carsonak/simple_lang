//@ rule: fun.main
//@ exit: 1
import std.core;
fun main() -> core.Result![(), str] { return core.Result.Err("failed"); }
