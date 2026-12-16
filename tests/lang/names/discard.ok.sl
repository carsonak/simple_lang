//@ rule: bind.discard
fun f() -> i64 { return 1; }
fun g() { _ = f(); }
