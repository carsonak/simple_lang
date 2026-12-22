//@ rule: simd.type
//@ trap: RT0016
fun main() {
    const a = Simd![u8, 4].splat(250);
    const b = Simd![u8, 4].splat(10);
    _ = a + b;
}
