//@ rule: result.try
//@ rule: result.unused
import std.core;
fun half(n: i64) -> core.Result![i64, str] { return core.Result.Ok(n); }
fun none() -> i64 { return half(1)?; }                        //~ S0018
fun other() -> core.Result![i64, i64] { return core.Result.Ok(half(1)?); } //~ S0018
fun unused() { half(1); } //~ S0037
