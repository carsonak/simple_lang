//@ rule: type.layout_c
@[layout(C)]
struct Point { x: i32; y: i32; }
fun main() { println(Point.{ x: 1, y: 2 }.x); }
