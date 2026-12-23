//@ rule: target.feature
//@ processor: x86_64
//@ flags: --target-cpu=x86-64
// A wide vector goes through memory: the caller does not know which registers the function uses.
type V = Simd![u64, 4];
@[noinline]
@[target_feature("avx2")]
fun twice(v: V) -> V { return v + v; }
// CHECK-DAG: define {{.*}}void @_.twice(ptr {{.*}}dereferenceable(32) %{{[^,]*}}, ptr {{.*}}dereferenceable(32) %{{[^,]*}})
@[noinline]
fun narrow(v: Simd![u64, 2]) -> Simd![u64, 2] { return v + v; }
// CHECK-DAG: define {{.*}}<2 x i64> @_.narrow(<2 x i64>
@[unsafe]
fun main() {
    if cpu_has("avx2") { println(twice(V.splat(1)).get(0)); }
    println(narrow(Simd![u64, 2].splat(1)).get(0));
}
