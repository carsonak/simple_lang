//@ rule: type.index
fun f(a: []i64, b: [2]str, p: *[2]str, small: u8) -> i64 {
    _ = p[0].len() + b[small][..1].len() + p[1..].len();
    _ = b[1].len();
    return a[0];
}
