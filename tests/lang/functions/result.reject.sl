//@ rule: result.try
//@ rule: result.unused
fun half(n: i64) -> Result![i64, str] { return Result.Ok(n); }
fun none() -> i64 { return half(1)?; }                        //~ S0018
fun other() -> Result![i64, i64] { return Result.Ok(half(1)?); } //~ S0018
fun unused() { half(1); } //~ S0037
