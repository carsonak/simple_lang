//@ rule: unsafe.intrinsic
//@ flags: -O3
@[intrinsic("ct_barrier")]
fun ct_barrier_u8(x: u8) -> u8;

@[noinline]
@[unsafe]
fun ct_eq4(a0: u8, a1: u8, a2: u8, a3: u8,
           b0: u8, b1: u8, b2: u8, b3: u8) -> bool {
    const d0 = ct_barrier_u8(a0 ^ b0);
    const d1 = ct_barrier_u8(a1 ^ b1);
    const d2 = ct_barrier_u8(a2 ^ b2);
    const d3 = ct_barrier_u8(a3 ^ b3);
    return (d0 | d1 | d2 | d3) == 0;
}
// CHECK: define {{.*}}i1 @_.ct_eq4(
// CHECK-NOT: br i1
// CHECK: call i8 asm sideeffect "", "=r,0"
// CHECK-NOT: br i1
// CHECK: ret i1

@[unsafe]
fun main() {
    if ct_eq4(1, 2, 3, 4, 1, 2, 3, 4) {
        println("ok");
    }
}
