//@ rule: interface.lend
import std.core;
interface Sink { fun put(self: *mut Self, s: str); fun last(self: *Self) -> str; }
struct Copies { text: String; fun put(self: *mut Self, s: str) { self.text = String(s); } fun last(self: *Self) -> str { return self.text as str; } }
struct Keeps { text: str; fun put(self: *mut Self, s: str) { self.text = s; } fun last(self: *Self) -> str { return self.text; } }
fun lent() -> *Sink { const c = Copies.{ text: String("a") }; return c.& as *Sink; } //~ S0041
fun main() {
    var k = Keeps.{ text: "a" };
    const m = k.&mut as *mut Sink; //~ S0041
    const b = core.Owned(Keeps.{ text: "a" }) as core.Owned![Sink]; //~ S0041
    var o = core.Owned(Copies.{ text: String("a") }) as core.Owned![Sink];
    const last = o.last();
    o.put("b");
    println(last); //~ S0042
    var c = Copies.{ text: String("a") };
    const s = c.& as *Sink;
    c.text = String("b");
    println(s.last()); //~ S0042
}
