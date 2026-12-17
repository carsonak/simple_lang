//@ rule: ref.signature
import std.collections;
struct Pair { text: str; n: u8; }
struct Slot![T] { v: Option![T]; fun out(self: *mut Self) -> Option![T] { return self.v.take(); } }
fun pick![T, U](x: *T, f: fun(*T) -> U) -> U { return f(x); }
fun main() {
    var v = collections.Vec![(str, u8)]();
    v.push(("a", 1));
    // The text was in the vector, and is no view into it.
    const last = v.pop().unwrap_or(("", 0));
    v.push(("b", 2));
    println(last.0);
    const s = String("text");
    const view = pick(s.&, fun(x: *String) -> str { return x.as_str(); });
    println(view);
}
