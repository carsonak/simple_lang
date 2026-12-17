//@ rule: type.array_elements
fun main() {
    const a: u8 = 7;
    const b: f32 = 2.5;
    println([1, a, 255]);
    println([-1, b, 0.5]);
    println([1, 2]);
    println([b, 1]);
}
