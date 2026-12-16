//@ rule: fun.capture
import std.core;
import std.collections as col;
struct Counter {
    n: i64;
    fun bump(self: *mut Self) -> i64 { const step = fun[self](by: i64) { self.n += by; }; step(1); step(2); return self.n; }
    fun twice(self: *Self) -> i64 { const double = fun[self]() -> i64 { return self.n * 2; }; return double(); }
}
fun counter() -> fun() -> i64 {
    const c = core.Cell(0);
    return fun[move c]() -> i64 { c.set(c.get() + 1); return c.get(); };
}
fun main() {
    var n = 1;
    const copy = fun[n]() -> i64 { return n; };
    n = 5;
    println(f"{copy()} {n}");
    const add = fun[n.&mut](by: i64) { n.* += by; };
    add(1);
    add(2);
    println(f"{n}");
    const look = fun[n.&]() -> i64 { return n.*; };
    println(f"{look()}");
    const s = String("kept");
    const len = fun[move s]() -> usize { return s.len(); };
    println(f"{len()}");
    var v: col.Vec![i64];
    const push = fun[v.&mut](x: i64) { v.push(x); };
    push(7);
    push(8);
    println(f"{v.len()}");
    var c = Counter.{ n: 1 };
    println(f"{c.bump()} {c.twice()}");
    const next = counter();
    const same = next;
    println(f"{next()} {same()} {next()}");
}
