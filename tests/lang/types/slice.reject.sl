//@ rule: type.slice
fun fill(xs: []mut i64) { xs[0] = 1; }
fun f(xs: []i64) {
    fill(xs);          //~ S0010
    const a = [1, 2, 3];
    fill(a[1..3]);     //~ S0010
}
