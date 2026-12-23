//@ rule: coroutine.wait
import std.time;
fun g(x: *mut i64) -> i64 { return x.*; }
fun consumed() {
    var x = 1;
    const t = cor g(x.&mut);
    _ = t.wait_timeout(time.millis(1));
    _ = wait t; //~ S0012
}
fun still_borrowed() {
    var x = 1;
    const t = cor g(x.&mut);
    const r = t.wait_timeout(time.millis(1));
    x = 2; //~ S0043
    _ = r;
}
fun not_a_time() {
    var x = 1;
    const t = cor g(x.&mut);
    _ = t.wait_timeout(5); //~ S0010
}
fun only_in_std() {
    var x = 1;
    const t = cor g(x.&mut);
    _ = t.is_done_within(5); //~ S0030
}
