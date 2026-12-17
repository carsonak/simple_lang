//@ rule: ref.change
struct C { r: i64; name: String; }
fun grow(c: *mut C) { c.r += 1; c.name.push_str("!"); }
fun main() {
    var c = C.{ r: 1, name: String("c") };
    var d = C.{ r: 2, name: String("d") };
    const both: [2]*mut C = [c.&mut, d.&mut];
    for s <- both {
        const name = both[0].name.as_str();
        grow(s);
        println(name); //~ S0042
    }
    var last = "";
    for s <- both {
        grow(s);
        println(last); //~ S0042
        last = s.name.as_str();
    }
}
