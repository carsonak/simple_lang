//@ rule: ref.change
import std.collections;
fun fill() -> collections.Vec![String] { return collections.Vec.from([String("one"), String("two")]); }
fun main() {
    var a = fill();
    const p = a[0].&;
    println((move a).len());
    println(p.*); //~ S0042
    var b = fill();
    const q = b[0].&;
    println(fill() == move b);
    println(q.*); //~ S0042
    var c = fill();
    const r = c[0].&;
    for s <- move c { println(s); }
    println(r.*); //~ S0042
    const t = (move a)[0].&; //~ S0012
    var d = fill();
    const u = (move d)[0].&;
    println(u.*); //~ S0041
}
