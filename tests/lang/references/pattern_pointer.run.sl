//@ rule: ref.pattern_pointer
// Names in a pattern for a pointer are pointers to the parts, whatever the types are.
import std.collections;
import std.core;
struct Plain { hits: i64; }
struct Named { hits: i64; name: String; }
enum Shape { Circle(f64), Rect(i64, i64), Text(String), Many(collections.Vec![i64]), Empty }

// The original changes, with and without a destructor in it.
fun hit![T](o: *mut Option![T], how: fun(*mut T)) {
    match o { Option.Some(p) => how(p), Option.None => {} }
}
fun Shape.grow(self: *mut Self) {
    match self {
        Shape.Circle(r) => { r.* *= 2.0; }
        Shape.Rect(w, h) => { w.* += 1; h.* += w.*; }
        Shape.Text(s) => s.push_str("!"),
        Shape.Many(v) => { v.push(v.len() as i64); }
        Shape.Empty => { self.* = Shape.Circle(0.5); }
    }
}
// Through a `*T` the parts can be read, and a reference to one may leave.
fun Shape.text(self: *Self) -> Option![*String] {
    return match self { Shape.Text(s) => Option.Some(s), _ => Option.None };
}
fun first(o: *mut Option![i64]) -> Option![*mut i64] {
    return match o { Option.Some(n) => Option.Some(n), Option.None => Option.None };
}
struct Tree { value: i64; left: Option![core.Owned![Tree]]; right: Option![core.Owned![Tree]]; }
fun Tree.insert(self: *mut Self, value: i64) {
    const side = if value < self.value { yield self.left.&mut; } else { yield self.right.&mut; };
    if const Option.Some(next) = side { next.insert(value); return; }
    side.* = Option.Some(core.Owned(Tree.{ value: value, left: Option.None, right: Option.None }));
}
fun Tree.sum(self: *Self) -> i64 {
    var total = self.value;
    if const Option.Some(t) = self.left.& { total += t.sum(); }
    if const Option.Some(t) = self.right.& { total += t.sum(); }
    return total;
}

fun main() {
    var plain: Option![Plain] = Option.Some(Plain.{ hits: 0 });
    if const Option.Some(p) = plain.&mut { p.hits += 1; }
    hit(plain.&mut, fun(p: *mut Plain) { p.hits += 1; });
    println(f"{plain}");
    var named: Option![Named] = Option.Some(Named.{ hits: 0, name: String("a") });
    if const Option.Some(n) = named.&mut { n.hits += 1; n.name.push_str("b"); }
    println(f"{named}");

    var shapes = [Shape.Circle(1.5), Shape.Rect(1, 2), Shape.Text(String("t")), Shape.Many(collections.Vec.from([7])), Shape.Empty];
    for i <- 0..shapes.len() { shapes[i].grow(); }
    println(f"{shapes[0]} {shapes[1]} {shapes[2]} {shapes[4]}");
    match shapes[3].& { Shape.Many(v) => println(f"{v.len()} {v[1]}"), _ => {} }
    if const Option.Some(s) = shapes[2].text() { println(s.*); }

    var number: Option![i64] = Option.Some(5);
    if const Option.Some(n) = first(number.&mut) { n.* = 6; }
    // `if var` is a copy.
    if var Option.Some(n) = number { n += 100; println(n); }
    println(f"{number}");

    var either: Union![i64, String] = 1;
    if const n: i64 = either.&mut { n.* += 1; }
    println(f"{either}");
    either = String("u");
    match either.&mut { s: String => { s.push_str("v"); } n: i64 => { n.* = 0; } }
    println(f"{either}");

    var tree = Tree.{ value: 5, left: Option.None, right: Option.None };
    for v <- [3, 8, 1, 4, 9] { tree.insert(v); }
    println(tree.sum());

    // Across a wait the pointer stays the same place.
    const task = cor fun() -> i64 {
        var held: Option![i64] = Option.Some(1);
        if const Option.Some(n) = held.&mut { yield; n.* += 1; }
        return held.unwrap_or(0);
    }();
    println(wait task);
}
