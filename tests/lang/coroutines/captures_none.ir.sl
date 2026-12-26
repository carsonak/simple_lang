//@ rule: ref.signature
//@ flags: -O0
// Automatic HIR non-capture analysis attaches captures(none) to pointer parameters that cannot
// escape, and omits it when a pointer is returned or cast to RawPtr.

@[noinline]
fun read_only(p: *i64) -> i64 {
    return p.*;
}

@[noinline]
fun bump_in_place(p: *mut i64) {
    p.* += 1;
}

@[noinline]
fun passthrough(p: *i64) -> *i64 {
    return p;
}

@[unsafe]
@[noinline]
fun to_raw(p: *i64) -> bool {
    return (p as RawPtr) == (0 as RawPtr);
}

fun main() {
    var x = 41;
    bump_in_place(x.&mut);
    const y = read_only(passthrough(x.&));
    if to_raw(x.&) { println("null"); }
    println(f"{y}");
}

// CHECK-LABEL: define void @_.bump_in_place(
// CHECK-SAME: captures(none)
// CHECK-LABEL: define ptr @_.passthrough(
// CHECK-NOT: captures(none)
// CHECK: )
// CHECK-LABEL: define i64 @_.read_only(
// CHECK-SAME: captures(none)
// CHECK-LABEL: define i1 @_.to_raw(
// CHECK-NOT: captures(none)
// CHECK: )
