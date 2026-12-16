//@ rule: bind.tuple
fun divmod(a: i64, b: i64) -> (i64, i64) { return (a / b, a % b); }
fun main() { const (q, r) = divmod(17, 5); const (_, s) = divmod(9, 5); println(f"{q} {r} {s}"); }
