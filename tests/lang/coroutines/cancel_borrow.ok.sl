//@ rule: ref.coroutine
fun read(p: *i64) -> i64 { return p.*; }
fun main() {
    var x = 4;
    const t = cor read(x.&);
    t.cancel();
    x = 5;
    _ = x;
}
