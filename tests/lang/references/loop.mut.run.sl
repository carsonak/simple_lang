//@ rule: ref.change
import std.collections;
struct C { r: i64; name: String; }
fun grow(c: *mut C) { c.r += 1; c.name.push_str("!"); }
fun main() {
    var c = C.{ r: 1, name: String("c") };
    var d = C.{ r: 2, name: String("d") };
    // Each round takes another pointer, so changing through it does no harm.
    const both: [2]*mut C = [c.&mut, d.&mut];
    for s <- both { grow(s); println(s.name); }
    var list = collections.Vec![*mut C]();
    list.push(c.&mut);
    list.push(d.&mut);
    for s <- list { grow(s); println(s.name); }
}
