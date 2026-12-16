//@ rule: ref.signature
fun pick(a: *i64, b: *i64) -> *i64 { return a; }
fun f(a: *i64) -> *i64 { return pick(a, a); }
