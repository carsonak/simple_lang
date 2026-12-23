//@ rule: type.size
// Code reads a vector as aligned as this system says, and asks for memory that is.
@[noinline]
fun first(p: *Simd![u64, 8]) -> u64 { return p.get(0) + p.get(7); }
// CHECK: define {{.*}}@_.first(ptr {{.*}}align 64
// CHECK: ret i64
fun main() {
    const v = Simd![u64, 8].splat(2);
    println(f"{first(v.&)}");
    // CHECK: call {{.*}}@slang_rt_shared_new(i64 {{.*}}64, i64 {{.*}}64,
    const any: Any = v;
    println(any);
}
