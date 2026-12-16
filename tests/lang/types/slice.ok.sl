//@ rule: type.slice
fun fill(xs: []mut i64) { xs[0] = 1; }
fun f() { var a = [1, 2, 3]; fill(a[1..3]); }
