//@ rule: ref.outlive
fun f() -> *i64 { var b: i64 = 7; const p = b.&; return p; } //~ S0041
