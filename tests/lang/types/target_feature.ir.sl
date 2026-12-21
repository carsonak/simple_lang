//@ rule: target.feature
@[noinline]
@[target_feature("aes,pclmul")]
fun aes_kernel(x: i64) -> i64 {
    if target_has("aes") and target_has("pclmul") {
        return x.wrapping_add(1);
    }
    return 0;
}
// CHECK: define {{.*}}i64 @_.aes_kernel(i64{{.*}}) #[[ATTR:[0-9]+]]
// CHECK: add i64
// CHECK-NOT: ret i64 0
// CHECK: {{^}}}

@[noinline]
fun baseline(x: i64) -> i64 {
    if target_has("avx512f") {
        return x.wrapping_add(999);
    }
    return x.wrapping_add(2);
}
// CHECK: define {{.*}}i64 @_.baseline(i64{{.*}})
// CHECK-NOT: add i64 {{.*}}, 999
// CHECK: add i64 {{.*}}, 2

// CHECK: attributes #[[ATTR]] = {{.*}}"target-features"="{{.*}}+aes,+pclmul{{.*}}"
@[unsafe]
fun main() {
    if cpu_has("aes") and cpu_has("pclmul") {
        println(f"{aes_kernel(1)}");
    }
    println(f"{baseline(10)}");
}
