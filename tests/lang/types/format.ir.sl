//@ rule: format.value
//@ flags: -O2
// A number is written into the memory of the String, which is taken once.
@[noinline]
fun text(n: i64) -> String { return f"number {n}"; }
// CHECK: define {{.*}} @_.text(
// CHECK-NOT: bigint
// CHECK-NOT: slang_rt_fmt
// CHECK: call {{.*}} @slang_rt_mem_alloc(
// CHECK-NOT: call {{.*}} @slang_rt_mem_alloc(
// CHECK: {{^}}}
fun main() { println(text(7)); }
