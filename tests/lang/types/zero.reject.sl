//@ rule: type.zero
struct Link { to: *i64; }
fun f() {
    var p: *i64;   //~ S0020
    var l: Link;   //~ S0020
}
