//@ rule: unsafe.intrinsic
@[intrinsic("llvm.bswap")]
fun bswap32(x: u32) -> u32;
@[intrinsic("llvm.fshl")]
fun fshl32(a: u32, b: u32, s: u32) -> u32;
@[intrinsic("llvm.fshr")]
fun fshr32(a: u32, b: u32, s: u32) -> u32;
@[intrinsic("llvm.uadd.with.overflow")]
fun uadd_ovf(a: u8, b: u8) -> (u8, bool);
@[intrinsic("llvm.usub.with.overflow")]
fun usub_ovf(a: u8, b: u8) -> (u8, bool);
@[intrinsic("add_carry")]
fun adc8(a: u8, b: u8, c: bool) -> (u8, bool);
@[intrinsic("sub_borrow")]
fun sbb8(a: u8, b: u8, b_in: bool) -> (u8, bool);
@[intrinsic("widening_mul")]
fun wmul64(a: u64, b: u64) -> (u64, u64);
@[intrinsic("ct_barrier")]
fun ct_barrier_u64(x: u64) -> u64;
@[intrinsic("black_box")]
fun black_box_vec(x: Simd![u32, 4]) -> Simd![u32, 4];

@[unsafe]
fun main() {
    const sw = bswap32(0x12345678);
    const fl = fshl32(1, 0, 4);
    const fr = fshr32(0, 16, 4);
    println(f"{sw} {fl} {fr}");

    const (ua, uao) = uadd_ovf(250, 10);
    const (us, uso) = usub_ovf(5, 10);
    const (ac, aco) = adc8(255, 0, true);
    const (sb, sbo) = sbb8(0, 0, true);
    println(f"{ua} {uao} {us} {uso} {ac} {aco} {sb} {sbo}");

    const (lo, hi) = wmul64(1 as u64 << 40, 1 as u64 << 40);
    const cb = ct_barrier_u64(42);
    const bv = black_box_vec(Simd![u32, 4].splat(7));
    println(f"{lo} {hi} {cb} {bv}");
}
