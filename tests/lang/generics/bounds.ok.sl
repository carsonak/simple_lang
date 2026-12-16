//@ rule: generic.bounds
fun largest![T: Ord](a: T, b: T) -> T { if a < b { return b; } return a; }
fun f() -> i64 { return largest(1, 2); }
