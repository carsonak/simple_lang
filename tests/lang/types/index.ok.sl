//@ rule: type.index
fun f(a: []i64, b: [2]str) -> i64 {
    _ = b[1].len();
    return a[0];
}
