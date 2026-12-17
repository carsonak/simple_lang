//@ rule: format.spec
fun f(a: i64, b: f64) { println(f"{a:x} {a:b} {a:o} {b:.3f} {a:é^65535} {b:.65535}"); }
