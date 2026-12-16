//@ rule: type.array_length
const N = 4;
fun f() {
    var N = 2; // hides the constant
    N = 3;
    const a: [N]u8 = [0 as u8; 4]; //~ S0007
}
