//@ rule: type.array_elements
fun main() {
    const a: u8 = 7;
    const b: i32 = 1;
    _ = [300, a]; //~ S0004
    _ = [a, b]; //~ S0010
    _ = [1, "x"]; //~ S0010
    _ = [a, -1]; //~ S0004
}
