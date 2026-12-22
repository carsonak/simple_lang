//@ rule: simd.type
//@ trap: RT0010
fun main() {
    const buf: [3]u32 = [1, 2, 3];
    _ = Simd![u32, 4].load(buf[..], 0);
}
