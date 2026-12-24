//@ rule: fun.c_variadic
//@ processor: x86_64
// C widens what it does not name: small integers to `int`, and `f32` to `f64`.
extern "C" fun show(format: RawPtr, ...);
@[unsafe]
fun all(small: i8, letter: u16, ratio: f32, wide: i64) {
    show(0 as RawPtr, small, letter, ratio, wide, true);
}
fun main() { all(1, 2, 1.5, 3); }
// CHECK: define {{.*}}void @_.all(
// CHECK-DAG: sext i8 {{.*}} to i32
// CHECK-DAG: zext i16 {{.*}} to i32
// CHECK-DAG: fpext float {{.*}} to double
// CHECK: call void (ptr, ...) @show(ptr {{.*}}, i32 {{.*}}, i32 {{.*}}, double {{.*}}, i64 {{.*}}, i32
// CHECK: declare void @show(ptr{{.*}}, ...)
