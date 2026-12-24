//@ rule: unsafe.intrinsic
//@ processor: x86_64
@[intrinsic("llvm.x86.aesni.aesenc")]
fun aesenc(state: Simd![u64, 2], key: Simd![u64, 2]) -> Simd![u64, 2];

@[intrinsic("llvm.x86.pclmulqdq")]
fun pclmul(a: Simd![u64, 2], b: Simd![u64, 2], imm: u8) -> Simd![u64, 2];

@[noinline]
@[unsafe]
@[target_feature("aes,pclmul")]
fun aes_clmul_step(s: Simd![u64, 2], k: Simd![u64, 2]) -> Simd![u64, 2] {
    const a = aesenc(s, k);
    return pclmul(a, k, 0);
}
// CHECK: define {{.*}}<2 x i64> @_.aes_clmul_step(
// CHECK: call <2 x i64> @llvm.x86.aesni.aesenc(
// CHECK: call <2 x i64> @llvm.x86.pclmulqdq(
// CHECK: ret <2 x i64>

@[unsafe]
fun main() {
    if cpu_has("aes") and cpu_has("pclmul") {
        const z = Simd![u64, 2]();
        println(f"{aes_clmul_step(z, z)}");
    }
}
