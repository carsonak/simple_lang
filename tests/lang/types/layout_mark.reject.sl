//@ rule: type.layout_c
@[layout(rust)] //~ S0052
struct Point { x: i32; y: i32; }
fun main() { println(Point.{ x: 1, y: 2 }.x); }
@[layout(c)] //~ S0052
struct Size { x: i32; y: i32; }
