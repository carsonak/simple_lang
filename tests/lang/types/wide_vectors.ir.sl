//@ rule: type.size
// Code reads any vector from memory as if it were aligned to 16 bytes.
@[noinline]
fun first(p: *Simd![u64, 8]) -> u64 { return p.get(0) + p.get(7); }
// CHECK: define {{.*}}@_.first(ptr {{.*}}align 16
// CHECK-NOT: align 64
// CHECK: load {{.*}}, align 16
// CHECK: ret i64
fun main() {
    const v = Simd![u64, 8].splat(2);
    println(f"{first(v.&)}");
}
