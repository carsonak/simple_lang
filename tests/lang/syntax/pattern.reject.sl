//@ rule: syntax.pattern
fun f(a: i64) -> i64 {
    return match a { + => 10, _ => 0 }; //~ P0007
}
