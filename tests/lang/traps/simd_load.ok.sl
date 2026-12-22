//@ rule: simd.type
fun main() {
    const buf: [4]u32 = [1, 2, 3, 4];
    _ = Simd![u32, 4].load(buf[..], 0);
}
