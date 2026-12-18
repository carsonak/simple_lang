//@ rule: interface.value
import std.collections;
import std.core;
interface Shape {
    fun area(self: *Self) -> f64;
    fun grow(self: *mut Self, by: f64);
    fun name(self: *Self) -> str;
}
struct Circle {
    r: f64;
    label: String;
    fun area(self: *Self) -> f64 { return 3.0 * self.r * self.r; }
    fun grow(self: *mut Self, by: f64) { self.r *= by; }
    fun name(self: *Self) -> str { return self.label as str; }
    fun drop(self: *mut Self) { println(f"drop {self.label}"); }
}
enum Flat {
    Square(f64),
    Nothing,
    fun area(self: *Self) -> f64 { return match self.* { Flat.Square(s) => s * s, Flat.Nothing => 0.0 }; }
    fun grow(self: *mut Self, by: f64) { match self.* { Flat.Square(s) => { self.* = Flat.Square(s * by); }, Flat.Nothing => {} } }
    fun name(self: *Self) -> str { return "flat"; }
}
fun show(s: *Shape) { println(f"{s.name()} {s.area()}"); }
fun twice(s: *mut Shape) { s.grow(2.0); show(s as *Shape); }
fun circle(r: f64, name: str) -> core.Owned![Shape] {
    return core.Owned(Circle.{ r: r, label: String(name) }) as core.Owned![Shape];
}
fun lend![T: Shape](x: *T) -> f64 { return (x as *Shape).area(); }
fun main() {
    var c = Circle.{ r: 2.0, label: String("c") };
    show(c.& as *Shape);
    twice(c.&mut as *mut Shape);
    println(lend(c.&));
    var flat = Flat.Square(1.5);
    const both: [2]*mut Shape = [c.&mut as *mut Shape, flat.&mut as *mut Shape];
    for s <- both { twice(s); }

    var all = collections.Vec![core.Owned![Shape]]();
    all.push(circle(1.0, "first"));
    all.push(core.Owned(Flat.Square(3.0)) as core.Owned![Shape]);
    all.push(circle(2.0, "last"));
    for s <- all { show(s.*.&); }
    all[0].grow(3.0);
    var sum = 0.0;
    for s <- all { sum += s.area(); }
    println(sum);
    const _gone = all.pop();
    // Two pointers are equal when they lead to the same value.
    println((c.& as *Shape) == (c.& as *Shape));
    println([c.& as *Shape] == [flat.& as *Shape]);
    println("end");
}
