//@ rule: type.immutable
//@ rule: ref.pattern
enum E { A(i64), B(String) }
fun change(e: *mut E) { if var E.B(s) = e.* { s.push_str(" by pointer"); } }
fun make() -> E { return E.B(String("new")); }
fun main() {
    var e = E.B(String("text"));
    if var E.B(s) = e { s.push_str(" in place"); }
    change(e.&mut);
    println(f"{e}");
    if var E.B(s) = make() { s.push_str("er"); println(s); }
    // A number is copied, so the name is a variable of its own.
    const n = E.A(1);
    if var E.A(x) = n { x += 1; println(x); }
    println(f"{n}");
    var u: Union![i64, String] = String("union");
    if var s: String = u { s.push_str("!"); }
    if const s: String = u { println(s); }
}
