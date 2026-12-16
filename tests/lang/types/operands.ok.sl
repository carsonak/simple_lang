//@ rule: expr.operands
fun f(a: i32, b: i64, s: str, t: bool) -> bool {
    const c = a as i64 + b;
    return s < "b" and t == true and 'a' < 'b' and c > 0;
}
