//@ rule: ref.closure
fun f() -> fun() -> usize { const s = String("a"); return fun[move s]() -> usize { return s.len(); }; }
