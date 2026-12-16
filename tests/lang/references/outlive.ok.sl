//@ rule: ref.outlive
//@ rule: ref.operators
fun f(p: *i64) -> *i64 { const q = p.*.&; return q; }
fun g() -> i64 { var x = 1; const p = x.&mut; p.* = 2; return x; }
