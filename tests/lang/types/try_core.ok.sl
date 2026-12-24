//@ rule: result.try
// Enums of a program may have variants with the names of those in `std.core`.
enum Search { Found(i64), None }
enum Outcome { Err(str), Ok(i64) }
fun digits() -> Result![i64, str] { return Result.Ok(1); }
fun double() -> Result![i64, str] { return Result.Ok(digits()? * 2); }
fun found(s: Search) -> Option![i64] { return match s { Found(n) => Option.Some(n), None => Option.None }; }
fun half(s: Search) -> Option![i64] { return Option.Some(found(s)? / 2); }
fun main() {
    const n = match Outcome.Ok(1) { Ok(n) => n, Err(_) => 0 };
    println(f"{double().is_ok()} {half(Search.Found(4)).is_some()} {half(Search.None).is_some()} {n}");
}
