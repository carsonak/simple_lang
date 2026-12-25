//@ rule: type.literal
const LARGEST = 1.7976931348623157e308;
const LARGEST_F32: f32 = 3.4028234e38;
fun main() {
    const a = -1.7976931348623157e308;
    const b: f32 = 340282346638528859811704183484516925440;
    println(a + LARGEST);
    println(b == LARGEST_F32);
    println(1e-999 == 0.0); // too small is no error: 0 is the nearest number
}
