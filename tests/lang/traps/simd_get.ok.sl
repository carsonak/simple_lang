//@ rule: simd.type
fun main() {
    const v = Simd![u32, 4].splat(7);
    _ = v.get(3);
}
