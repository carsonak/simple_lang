//@ rule: fun.directive
@[noinline] fun a(x: i64) -> i64 { return x; }
@[inline] fun b(x: i64) -> i64 { return x; }
fun main() { _ = a(1) + b(2); }
// CHECK: define i64 @_.a({{.*}} [[A:#[0-9]+]]
// CHECK: define i64 @_.b({{.*}} [[B:#[0-9]+]]
// CHECK-DAG: attributes [[A]] = { {{.*}}noinline
// CHECK-DAG: attributes [[B]] = { {{.*}}alwaysinline
