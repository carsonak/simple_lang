//@ rule: test.files
//@ rule: test.form
@[test] //~ S0045
fun takes(x: i64) { }
@[test] //~ S0045
fun generic![T]() { }
@[test]
fun number() -> i64 { return 1; } //~ S0045
@[traps("RT0010")] //~ S0045
fun not_a_test() { }
@[test] @[traps("S0041")] //~ S0045
fun no_trap() { }
@[test] @[traps(oops)] //~ S0045
fun no_code() { }
struct S {
    x: i64;
    @[test] //~ S0045
    fun method(self: *Self) { }
}
