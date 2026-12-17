//@ rule: ref.signature
import std.collections;
fun pick![T, U](x: *T, f: fun(*T) -> U) -> U { return f(x); }
struct Lazy![T] { text: String; make: fun(*String) -> T; fun get(self: *Self) -> T { return (self.make)(self.text.&); } }
interface Source![T] { fun view(self: *Self) -> T; }
struct Text { s: String; fun view(self: *Self) -> str { return self.s.as_str(); } }
fun from![T, S: Source![T]](s: *S) -> T { return s.view(); }
fun main() {
    var v = collections.Vec![(str, u8)]();
    var owner = String("a");
    v.push((owner.as_str(), 1));
    const last = v.pop().unwrap_or(("", 0));
    owner = String("b");
    println(last.0); //~ S0042
    var s = String("text");
    const view = pick(s.&, fun(x: *String) -> str { return x.as_str(); });
    s = String("other");
    println(view); //~ S0042
    var lazy = Lazy![str].{ text: String("x"), make: fun(x: *String) -> str { return x.as_str(); } };
    const made = lazy.get();
    lazy.text = String("y");
    println(made); //~ S0042
    var text = Text.{ s: String("t") };
    const seen = from![str, Text](text.&);
    text.s = String("u");
    println(seen); //~ S0042
}
