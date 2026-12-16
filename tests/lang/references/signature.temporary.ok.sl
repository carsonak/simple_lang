//@ rule: ref.signature
struct View { s: str; fun get(self: *Self) -> str { return self.s; } }
fun view(s: *String) -> View { return View.{ s: s.as_str() }; }
fun main() {
    var t = String("text");
    const v = view(t.&).get();
    println(v);
    t.clear();
}
