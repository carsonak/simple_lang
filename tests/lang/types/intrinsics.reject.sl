//@ rule: unsafe.intrinsic
//@ processor: x86_64
@[intrinsic("not_an_intrinsic")]
fun bad_name(x: u32) -> u32; //~ S0052

@[intrinsic("llvm.bswap")]
fun bad_sig(x: u8) -> u8; //~ S0052

@[intrinsic("llvm.bswap")]
fun bswap32(x: u32) -> u32;

@[intrinsic("llvm.x86.aesni.aesenc")]
fun aesenc(state: Simd![u64, 2], key: Simd![u64, 2]) -> Simd![u64, 2];

@[intrinsic("llvm.x86.pclmulqdq")]
fun pclmul(a: Simd![u64, 2], b: Simd![u64, 2], imm: u8) -> Simd![u64, 2];

fun safe_caller(x: u32) -> u32 {
    return bswap32(x); //~ S0038
}

@[unsafe]
fun missing_feat(v: Simd![u64, 2]) -> Simd![u64, 2] {
    return aesenc(v, v); //~ S0013
}

@[unsafe]
@[target_feature("pclmul")]
fun non_const_imm(v: Simd![u64, 2], imm: u8) -> Simd![u64, 2] {
    return pclmul(v, v, imm); //~ S0003
}
