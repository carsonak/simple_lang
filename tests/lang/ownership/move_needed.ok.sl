//@ rule: move.needed
fun take(s: String) {}
fun f() -> String { const s = String("a"); take(move s); const t = String("b"); return t; }
