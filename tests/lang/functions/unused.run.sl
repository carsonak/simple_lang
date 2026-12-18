//@ rule: result.unused
fun say(text: str) -> i64 { println(text); return 1; }
fun nothing() {}
fun quiet() -> i64 { return 2; }
fun unit() -> () { return (); }
fun check(fine: bool) -> Result![(), str] {
    if not fine { return Result.Err("wrong"); }
    return Result.Ok(());
}
fun same![T](x: T) -> T { return x; }
fun f() -> Result![(), str] {
    _ = say("called");
    nothing();
    unit();
    check(true)?;
    // This instance gives nothing.
    same(());
    if ON { _ = say("in an if"); }
    match 1 { 1 => nothing(), _ => panic("no"), }
    cor quiet();
    return Result.Ok(());
}
fun main() { println(f"{f().is_ok()}"); }
const ON = true;
