//@ rule: interface.lend
import std.core;
interface Sink { fun put(self: *mut Self, s: str); fun last(self: *Self) -> str; }
struct Lines { text: String; prefix: str; fun put(self: *mut Self, s: str) { self.text.push_str(s); } fun last(self: *Self) -> str { return self.text as str; } }
struct Copies { text: String; fun put(self: *mut Self, s: str) { self.text = String(s); } fun last(self: *Self) -> str { return self.text as str; } }
struct Keeps { text: str; fun put(self: *mut Self, s: str) { self.text = s; } fun last(self: *Self) -> str { return self.text; } }
fun local(to: *mut Sink) { const s = String("gone after the call"); to.put(s.as_str()); }
fun generic![T: Sink](to: *mut T, s: str) { to.put(s); }
fun lent(k: *Sink) -> str { return k.last(); }
fun main() {
    var c = Copies.{ text: String("a") };
    local(c.&mut as *mut Sink);
    var k = Keeps.{ text: "a" };
    generic(k.&mut, "b");
    const read = k.& as *Sink;
    println(read.last());
    var o = core.Owned(Copies.{ text: String("a") }) as core.Owned![Sink];
    const last = o.last();
    println(last);
    o.put("b");
    println(lent(o.*.&));
}
