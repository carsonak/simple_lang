//@ rule: type.zero
struct Link { to: *i64; }
struct Needs { v: i64; fun new(v: i64) -> Self { return Needs.{ v: v }; } }
struct Outer { inner: Needs; }
enum Shape { Circle(f64), Empty, }
fun f() {
    var p: *i64;   //~ S0020
    var l: Link;   //~ S0020
    var n: Needs;  //~ S0020
    var o: Outer;  //~ S0020
    var s: Shape;  //~ S0020
    var a: [2]Shape;  //~ S0020
    _ = Link();    //~ S0020
    _ = Shape();   //~ S0020
    _ = Needs();   //~ S0016
}
