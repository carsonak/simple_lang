//@ rule: match.generic
// An arm for a type that a union does not have is there for other instances.
fun kind![T](x: T) -> str {
    return match x { _: i64 => "whole", _: u8 => "byte", s: str => s, _ => "other" };
}
fun either![A, B](x: A, y: B) -> i64 {
    _ = y;
    return match x { _: A => 1, _: B => 2, _ => 3 };
}
fun main() {
    const u: Union![i64, str] = 5;
    const v: Union![i64, str] = "text";
    const w: Union![bool, char] = true;
    println(f"{kind(u)} {kind(v)} {kind(w)} {kind(3 as u8)} {kind('c')}");
    println(either(1, 2));
}
