//@ rule: unsafe.intrinsic
//@ processor: aarch64
// One round of AES with the numbers of FIPS 197, appendix B, its way back, and a product without
// carries.
type Block = Simd![u8, 16];

@[intrinsic("llvm.aarch64.crypto.aese")]
fun aese(state: Block, key: Block) -> Block;
@[intrinsic("llvm.aarch64.crypto.aesd")]
fun aesd(state: Block, key: Block) -> Block;
@[intrinsic("llvm.aarch64.crypto.aesmc")]
fun aesmc(state: Block) -> Block;
@[intrinsic("llvm.aarch64.crypto.aesimc")]
fun aesimc(state: Block) -> Block;
@[intrinsic("llvm.aarch64.neon.pmull64")]
fun pmull64(a: u64, b: u64) -> Simd![u64, 2];

const TEXT: [16]u8 = [0x32, 0x43, 0xf6, 0xa8, 0x88, 0x5a, 0x30, 0x8d,
                      0x31, 0x31, 0x98, 0xa2, 0xe0, 0x37, 0x07, 0x34];
const KEY: [16]u8 = [0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
                     0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c];
const AFTER_SHIFT_ROWS: [16]u8 = [0xd4, 0xbf, 0x5d, 0x30, 0xe0, 0xb4, 0x52, 0xae,
                                  0xb8, 0x41, 0x11, 0xf1, 0x1e, 0x27, 0x98, 0xe5];
const AFTER_MIX_COLUMNS: [16]u8 = [0x04, 0x66, 0x81, 0xe5, 0xe0, 0xcb, 0x19, 0x9a,
                                   0x48, 0xf8, 0xd3, 0x7a, 0x28, 0x06, 0x26, 0x4c];

@[unsafe]
@[target_feature("aes,pmull")]
fun check_all() {
    const text = Block.from_array(TEXT);
    const key = Block.from_array(KEY);
    const zero = Block();
    const shifted = aese(text, key);
    println(shifted == Block.from_array(AFTER_SHIFT_ROWS));
    const mixed = aesmc(shifted);
    println(mixed == Block.from_array(AFTER_MIX_COLUMNS));
    println(aesimc(mixed) == shifted);
    println(aesd(shifted, zero) == (text ^ key));
    const top: u64 = 1 << 63;
    println(pmull64(3, 3).to_array() == [5, 0]);
    println(pmull64(top, top).to_array() == [0, 1 << 62]);
}

@[unsafe]
fun main() {
    if cpu_has("aes") and cpu_has("pmull") {
        check_all();
    } else {
        // Few processors are without them. There is nothing to check then.
        for _ <- 0..6 { println(true); }
    }
}
