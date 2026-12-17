//@ rule: interface.value
import std.core;
interface Shape { fun area(self: *Self) -> i64; fun grow(self: *mut Self); }
struct Sq { s: i64; fun area(self: *Self) -> i64 { return self.s; } fun grow(self: *mut Self) { self.s += 1; } }
struct Dot { s: i64; }
fun whole(s: Shape) {} //~ S0062
fun any![T](x: *T) {}
fun main() {
    const c = Sq.{ s: 1 };
    const s = c.& as *Shape;
    s.grow(); //~ S0010
    s.volume(); //~ S0030
    _ = s.area(1); //~ S0016
    const copy = s.*; //~ S0062
    const t: *Shape = c.&; //~ S0010
    const u = c as *Shape; //~ S0034
    const v = c.& as *mut Shape; //~ S0034
    const back = s as *Sq; //~ S0034
    const d = Dot.{ s: 1 };
    const w = d.& as *Shape; //~ S0008
    any(s); //~ S0062
    const list: []Shape = []; //~ S0062
    const o = core.Owned(c) as core.Owned![Shape];
    o.grow(); //~ S0005
    const p = core.Owned![Shape](Sq.{ s: 1 }); //~ S0016
}
