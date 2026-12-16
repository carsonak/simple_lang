//@ rule: ref.signature
// The signature does not say that the result never points into 'b'.
fun pick(a: *i64, b: *i64) -> *i64 { return a; }
fun f(a: *i64) -> *i64 { const x = 1; return pick(a, x.&); } //~ S0041
