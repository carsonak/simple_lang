//@ rule: unsafe.raw
//@ flags: -O1
// Copying memory through the runtime becomes LLVM's own copy, which it can
// shorten or remove; a trap is a call that never returns.
extern "C" fun slang_rt_mem_copy(dst: RawPtr, src: RawPtr, n: i64);

@[unsafe]
@[noinline]
fun copy(a: *mut [4]i64, b: *[4]i64) {
    slang_rt_mem_copy(a as RawPtr, b as RawPtr, 32);
}

@[noinline]
fun at(v: []i64, i: usize) -> i64 { return v[i]; }

fun main() {
    var a: [4]i64 = [0; 4];
    const b: [4]i64 = [1, 2, 3, 4];
    copy(a.&mut, b.&);
    println(at(a[..], 2));
}
// CHECK-LABEL: define {{.*}} @_.copy(
// CHECK-NOT: call {{.*}}slang_rt_mem_copy
// CHECK: {{^}}}
// CHECK: declare void @slang_rt_panic(ptr, ptr) {{.*}}#[[PANIC:[0-9]+]]
// CHECK: attributes #[[PANIC]] = { cold noreturn nounwind {{.*}}}
