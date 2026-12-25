//@ rule: ref.change
//@ rule: ref.coroutine
struct Inner { text: String; n: i64; fun grow(self: *mut Self) { self.text.push_str("more"); } }
struct S { a: String; inner: Inner; }
fun make() -> S { return S.{ a: f"a{1}", inner: Inner.{ text: f"b{2}", n: 0 } }; }
fun set(p: *mut i64) { p.* = 1; }
fun same() { var s = make(); const v = s.a[..]; s.a.push_str("x"); println(v); } //~ S0042
fun whole() { var s = make(); const v = s.a[..]; s = make(); println(v); } //~ S0042
fun outer() { var s = make(); const v = s.inner.text[..]; s.inner.grow(); println(v); } //~ S0042
fun inside() { var s = make(); const v = s.inner.&; s.inner.text.clear(); println(v.text); } //~ S0042
fun moved() { var s = make(); const v = s.a[..]; const t = move s; println(v); println(t.a); } //~ S0042
fun gone() { var v: str = ""; { const s = make(); v = s.inner.text[..]; } println(v); } //~ S0041
fun elements() { var xs = [f"a{1}", f"b{2}"]; const v = xs[0][..]; xs[1] = f"c{3}"; println(v); } //~ S0042
fun task() {
    var s = make();
    const t = cor set(s.inner.n.&mut);
    s.a.push_str("fine");
    s.inner.n = 5; //~ S0043
    wait t;
}
fun main() { same(); whole(); outer(); inside(); moved(); gone(); elements(); task(); }
