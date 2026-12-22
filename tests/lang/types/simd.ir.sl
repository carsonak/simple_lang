//@ rule: simd.type
@[noinline]
fun add_vecs(a: Simd![u32, 4], b: Simd![u32, 4]) -> Simd![u32, 4] {
    return a.wrapping_add(b);
}
// CHECK: define {{.*}}<4 x i32> @_.add_vecs(<4 x i32>{{.*}}, <4 x i32>{{.*}})
// CHECK: add <4 x i32>
// CHECK: ret <4 x i32>
fun main() {
    const v = add_vecs(Simd![u32, 4].splat(1), Simd![u32, 4].splat(2));
    println(f"{v}");
}
