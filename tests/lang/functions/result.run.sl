//@ rule: result.try
//@ rule: result.unused
import std.core;
fun half(n: i64) -> core.Result![i64, str] { if n % 2 != 0 { return core.Result.Err("odd"); } return core.Result.Ok(n / 2); }
fun quarter(n: i64) -> core.Result![i64, str] { return core.Result.Ok(half(half(n)?)?); }
fun main() {
    _ = half(3);
    println(f"{quarter(8).unwrap_or(-1)} {quarter(6).unwrap_or(-1)}");
}
