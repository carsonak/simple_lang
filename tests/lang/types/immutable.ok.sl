//@ rule: type.immutable
struct P { x: i64; }
fun set(p: *mut P, xs: []mut i64) { p.x = 1; xs[0] = 2; }
fun f() { var p = P.{ x: 0 }; var a = [1, 2]; set(p.&mut, a[..]); p.x = 3; }
