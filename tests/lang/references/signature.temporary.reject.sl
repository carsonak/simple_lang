//@ rule: ref.signature
struct View { s: str; fun get(self: *Self) -> str { return self.s; } }
fun view(s: *String) -> View { return View.{ s: s.as_str() }; }
fun main() {
    var t = String("text");
    // The view is gone after this line, what it showed is not.
    const v = view(t.&).get();
    t.clear();
    println(v); //~ S0042
}
