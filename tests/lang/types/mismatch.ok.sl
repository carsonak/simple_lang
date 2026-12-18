//@ rule: type.mismatch
fun read(p: *i64, xs: []i64) -> i64 { return p.* + xs[0]; }
fun f() -> i64 {
    var n: i64 = 1;
    var a: [2]i64 = [1, 2];
    const _u: Union![i64, str] = "text";
    const _any: Any = n;
    return read(n.&mut as *i64, a[..]) + read(n.&, a[..]);
}
