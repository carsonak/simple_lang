//@ rule: fun.list
// Spreading a slice, mutable slice, or fixed array alone borrows it directly with zero copy.
@[noinline]
fun sum(...numbers: i64) -> i64 {
    var total = 0;
    for n <- numbers { total += n; }
    return total;
}

@[noinline]
fun spread_slice(xs: []i64) -> i64 {
    return sum(...xs);
}

@[noinline]
fun spread_mut_slice(xs: []mut i64) -> i64 {
    return sum(...xs);
}

@[noinline]
fun spread_array(arr: *[3]i64) -> i64 {
    return sum(...arr.*);
}

fun main() {
    var a = [1, 2, 3];
    println(f"{spread_slice(a[..])} {spread_mut_slice(a[..])} {spread_array(a.&)}");
}

// CHECK-LABEL: define {{.*}}i64 @_.spread_array(
// CHECK-NOT: llvm.memcpy
// CHECK: call {{.*}}i64 @_.sum(
// CHECK: ret i64

// CHECK-LABEL: define {{.*}}i64 @_.spread_mut_slice(
// CHECK-NOT: llvm.memcpy
// CHECK: call {{.*}}i64 @_.sum(
// CHECK: ret i64

// CHECK-LABEL: define {{.*}}i64 @_.spread_slice(
// CHECK-NOT: llvm.memcpy
// CHECK: call {{.*}}i64 @_.sum(
// CHECK: ret i64
