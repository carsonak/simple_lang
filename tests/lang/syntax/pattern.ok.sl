//@ rule: syntax.pattern
fun f(a: i64) -> i64 {
    return match a { 1 => 10, -2 => 20, _ => 0 };
}
