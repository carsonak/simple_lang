//@ rule: result.try
//@ rule: result.unused
fun half(n: i64) -> Result![i64, str] { if n % 2 != 0 { return Result.Err("odd"); } return Result.Ok(n / 2); }
fun quarter(n: i64) -> Result![i64, str] { return Result.Ok(half(half(n)?)?); }
fun main() {
    _ = half(3);
    println(f"{quarter(8).unwrap_or(-1)} {quarter(6).unwrap_or(-1)}");
}
