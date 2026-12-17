//@ rule: test.check
pub fun area(w: i64, h: i64) -> i64 {
    check(w > 0); //~ S0045
    return w * h;
}
