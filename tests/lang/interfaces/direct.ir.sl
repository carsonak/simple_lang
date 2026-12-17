//@ rule: interface.value
//@ flags: -O2
// Where the type is known, the call needs no table.
interface Shape { fun area(self: *Self) -> i64; }
struct Sq { s: i64; @[noinline] fun area(self: *Self) -> i64 { return self.s * self.s; } }
@[noinline]
fun direct(x: i64) -> i64 { const s = Sq.{ s: x }; const shape = s.& as *Shape; return shape.area() + 1; }
// CHECK: define {{.*}} @_.direct(
// CHECK-NOT: load ptr
// CHECK: call {{.*}}Sq.area
// CHECK-NOT: load ptr
// CHECK: {{^}}}
fun main() { println(direct(3)); }
