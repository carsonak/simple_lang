//@ rule: module.prelude
// `Option`, `Result` and `Ordering` need no import.
fun half(n: i64) -> Option![i64] {
    if n % 2 == 1 { return Option![i64].None; }
    return Option![i64].Some(n / 2);
}
fun named(a: Ordering) -> str {
    return match a { Ordering.Less => "less", Ordering.Equal => "equal", Ordering.Greater => "greater", };
}
fun small(n: i64) -> Result![i64, str] {
    if n > 9 { return Result![i64, str].Err("too large"); }
    return Result![i64, str].Ok(n);
}
fun both(n: i64) -> Result![i64, str] {
    return Result![i64, str].Ok(small(n)? + small(n + 1)?);
}
fun main() {
    var none: Option![i64];
    none = half(8);
    println(f"{none.unwrap_or(0)} {half(3).is_none()} {named(Ordering.Greater)}");
    match both(9) { Result.Ok(n) => println(f"{n}"), Result.Err(e) => println(f"{e}"), }
    println(f"{both(4).unwrap_or(0)}");
}
