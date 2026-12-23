//@ rule: ref.coroutine
fun read(p: *i64) -> i64 { return p.*; }
fun f() -> i64 {
    var x = 4;
    const t = cor read(x.&);
    return wait t;
}
