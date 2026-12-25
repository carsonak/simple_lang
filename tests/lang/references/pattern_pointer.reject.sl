//@ rule: ref.pattern_pointer
enum E { A(i64), B(String) }
fun read_only(e: *E) { match e { E.A(n) => { n.* = 1; } E.B(s) => { println(s.*); } } } //~ S0005
fun of_constant() { const e = E.A(1); if const E.A(n) = e.&mut { n.* = 2; } } //~ S0005
fun changed_whole(e: *mut E) {
    if const E.B(s) = e {
        e.* = E.A(1);
        println(s.*); //~ S0042
    }
}
fun leaves() -> *i64 {
    var e = E.A(1);
    return match e.& { E.A(n) => n, E.B(_) => panic("no") }; //~ S0041
}
fun not_a_value(e: *mut E) -> i64 { return match e { E.A(n) => n, E.B(_) => 0 }; } //~ S0010
