//@ rule: ref.closure
fun f() -> fun() -> usize { const s = String("a"); return fun[s]() -> usize { return s.len(); }; } //~ S0041
