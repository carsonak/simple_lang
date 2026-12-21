//@ rule: simd.type
fun main() {
    const a = Simd![u8, 4].splat(200);
    const b = Simd![u8, 4].splat(10);
    _ = a + b;
}
