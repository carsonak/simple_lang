//@ rule: simd.type
//@ trap: RT0010
fun main() {
    var buf: [5]u32 = [0; 5];
    Simd![u32, 4].splat(1).store(buf[..], 2);
}
