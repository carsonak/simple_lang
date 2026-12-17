//@ rule: fun.call
fun f(a: i64, b: i64 = 2) -> i64 { return a + b; }
fun g() -> i64 { return f(1) + f(1, b: 3); }
