//@ rule: ref.split
import std.collections;
fun fill(part: []mut i64) { part[0] = 1; }
fun whole_while_lent() {
    var a = [1, 2, 3, 4];
    const (left, right) = a[..].split_at(2);
    a[0] = 5;
    left[0] = 1; //~ S0042
    println(right[0]); //~ S0042
}
fun cut_again() {
    var a = [1, 2, 3, 4];
    const s = a[..];
    const (left, _right) = s.split_at(3);
    const (_l, r) = s.split_at(1);
    r[0] = 1;
    left[0] = 1; //~ S0042
}
fun same_part() {
    var a = [1, 2, 3, 4];
    const (left, _right) = a[..].split_at(2);
    const one = cor fill(left);
    const two = cor fill(left); //~ S0043
    wait one;
    wait two;
}
fun whole_in_task() {
    var v = collections.Vec.from([1, 2, 3]);
    const (_left, right) = v[..].split_at(1);
    const one = cor fill(right);
    v.push(4); //~ S0043
    wait one;
}
fun only_read(s: []i64) { const (left, _r) = s.split_at(1); left[0] = 1; } //~ S0005
fun leaves() -> []mut i64 {
    var a = [1, 2, 3];
    const (left, _r) = a[..].split_at(1);
    return left; //~ S0041
}
fun wrong_count(s: []i64) { const (_a, _b) = s.split_at(); } //~ S0016
