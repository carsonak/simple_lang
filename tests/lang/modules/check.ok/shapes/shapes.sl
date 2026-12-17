//@ rule: test.check
/// Outside of tests, `check` is a name like any other.
fun check(value: bool) -> bool { return not value; }
pub fun area(w: i64, h: i64) -> i64 {
    assert(not check(true));
    return w * h;
}
