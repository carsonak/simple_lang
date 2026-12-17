//@ rule: ref.change
// A variable that is moved into a temporary has ended, the same as one that is moved elsewhere.
import std.collections;
fun fill() -> collections.Vec![String] { return collections.Vec.from([String("one"), String("two")]); }
fun main() {
    var a = fill();
    const p = a[0].&;
    println(p.*);
    println((move a).len());
    var b = fill();
    const q = b[0].&;
    println(q.*);
    println(fill() == move b);
    var c = fill();
    const r = c[0].&;
    println(r.*);
    for s <- move c { println(s); }
    var d = fill();
    println((move d)[0].len());
}
