//@ rule: ref.pattern_var
// `if var` makes copies, and these values are not copied by themselves.
enum E { A(i64), B(String) }
struct Holder { e: E; }
fun of_variable() { var e = E.B(String("q")); if var E.B(s) = e { s.push_str("x"); } } //~ S0005
fun of_pointer(e: *mut E) { if var E.B(s) = e.* { s.push_str("x"); } }                 //~ S0005
fun of_field(h: *Holder) { if var E.B(s) = h.e { s.push_str("x"); } }                  //~ S0005
fun of_union(u: *Union![i64, String]) { if var s: String = u.* { s.push_str("x"); } }  //~ S0005
