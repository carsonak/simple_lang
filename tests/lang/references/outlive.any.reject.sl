//@ rule: ref.outlive
fun f() -> Any { var x: i64 = 7; return x.&; } //~ S0041
