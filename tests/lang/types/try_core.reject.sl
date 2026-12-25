//@ rule: result.try
// Enums of a program whose variants have the names of those in `std.core`.
enum Search { Found(i64), None }
enum Outcome { Err(str), Ok(i64) }
fun first() -> Option![i64] { return Option.None; }
fun digits() -> Result![i64, str] { return Result.Err("none"); }
fun own() -> Outcome { return Outcome.Ok(1); }
fun search() -> Search { const n = first()?; return Search.Found(n); } //~ S0018
fun outcome() -> Outcome { const n = digits()?; return Outcome.Ok(n); } //~ S0018
fun result() -> Result![i64, str] { return Result.Ok(own()?); } //~ S0018
fun main() { _ = search(); _ = outcome(); _ = result(); }
