//@ rule: type.literal
fun main() {
    const a: u8 = 255;
    const b: i1 = -1;
    const c = 9223372036854775808;
    const d: f64 = 3;
    println(f"{a} {b} {b as i64} {b as f64} {true as i64} {c * 2} {d / 2.0}");
}
