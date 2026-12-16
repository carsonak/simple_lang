//@ rule: syntax.recovery
struct S { a: i64; b: i64; }
enum E { A, B }
fun f(a: i64) -> i64 {
    return match a { 1 => 2, _ => 3 };
}
