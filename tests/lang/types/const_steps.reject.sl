//@ rule: const.type
//@ rule: trap.overflow
// The end would fit, but a step before it does not.
const A: u8 = 200;
const B: u8 = A + 100 - 100; //~ S0004
const C = A + 100 > 250; //~ S0004
const E = A < 300; //~ S0004
const F: [2]u8 = [1, A * 2]; //~ S0004
const G: i8 = -128 / -1; //~ S0004
const H: bigrat = 1 / 2; //~ S0003
struct T { a: [A + 100 - 250]u8; } //~ S0004
fun main() {
    const x: u8 = 255 + 1; //~ S0004
    const y: u8 = 100;
    const z = y + y + y; //~ S0004
}
