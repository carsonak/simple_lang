//@ rule: type.literal
const LARGE = 1e309; //~ S0004
const LARGE_F32: f32 = 3.5e38; //~ S0004
fun main() {
    const a = 1.8e308; //~ S0004
    const b: f32 = -1e39; //~ S0004
    const c: f32 = 400000000000000000000000000000000000000; //~ S0004
    println(a + LARGE + (b + c + LARGE_F32) as f64);
}
