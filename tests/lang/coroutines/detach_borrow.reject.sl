//@ rule: ref.coroutine
fun read(p: *i64) -> i64 { return p.*; }
fun f() {
    var x = 4;
    const t = cor read(x.&);
    t.detach(); //~ S0043
}
