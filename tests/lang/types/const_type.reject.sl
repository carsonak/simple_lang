//@ rule: const.type
const A: u8 = 5;
const B: u16 = A; //~ S0010
const C: u16 = 5;
const D = A + C; //~ S0028
const E: f32 = 1.5;
const F: f64 = E; //~ S0010
const G = [A, C]; //~ S0010
const H = 0xD800 as char; //~ S0003
const I = A + 300; //~ S0004
const N = 4;
const J: u8 = N; //~ S0010
const K = 1.0 / 0.0; //~ S0003
fun main() {}
