//@ rule: generic.bounds
struct P { x: i64; }
fun largest![T: Ord](a: T, b: T) -> T { if a < b { return b; } return a; }
fun add![T](a: T, b: T) -> T { return a + b; } //~ S0028
fun f(p: P) { _ = largest(p, p); }             //~ S0008
