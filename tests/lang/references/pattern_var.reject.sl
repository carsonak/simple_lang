//@ rule: type.immutable
// `if var` names a part that stays in the value, so the value must be one that may change.
enum E { A(i64), B(String) }
struct Holder { e: E; }
fun of_constant() { const e = E.B(String("q")); if var E.B(s) = e { s.push_str("x"); } } //~ S0005
fun of_pointer(e: *E) { if var E.B(s) = e.* { s.push_str("x"); } }                       //~ S0005
fun of_parameter(e: E) { if var E.B(s) = e { s.push_str("x"); } }                        //~ S0005
fun of_field(h: *Holder) { if var E.B(s) = h.e { s.push_str("x"); } }                    //~ S0005
fun of_union(u: *Union![i64, String]) { if var s: String = u.* { s.push_str("x"); } }    //~ S0005
