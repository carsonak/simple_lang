//@ rule: ref.pattern_var
// `if var` makes variables of its own, so the value stays as it was.
enum E { A(i64), B(String) }
struct Two { a: i64; b: i64; }
fun make() -> E { return E.B(String("new")); }
fun main() {
    const n = E.A(1);
    if var E.A(x) = n { x += 1; println(x); }
    println(f"{n}");
    var o: Option![Two] = Option.Some(Two.{ a: 1, b: 2 });
    if var Option.Some(t) = o { t.a = 10; println(t.a + t.b); }
    println(f"{o}");
    // What only the `if` has is handed over.
    if var E.B(s) = make() { s.push_str("er"); println(s); }
}
