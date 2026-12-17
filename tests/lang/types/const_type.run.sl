//@ rule: const.type
const A: u8 = 250;
const B = A;
const C: u16 = A as u16 + 10;
const D = (A as u16 + 10) as u8;
const E = -1 as i8 as u8;
const F: f32 = 0.1;
const G = F * 3;
const H: f64 = 2 * 3.5 + A as f64;
const I = 'a' as u32 as char;
const J = ~A;
const K = A < 251;
const L = [A, 1, B];
const M: bigint = A as bigint;
const N = 7.0 > 6;
const O = F * 0.7 + F;
fun main() {
    const b: u8 = B; const d: u8 = D; const e: u8 = E; const g: f32 = G; const j: u8 = J; const l: [3]u8 = L; const i: char = I;
    println(f"{b} {C} {d} {e} {g} {H} {i} {j} {K} {l} {M} {N}");
    // The same as in a function.
    const f: f32 = 0.1; const x: u8 = 250;
    println(f"{g == f * 3 and O == f * 0.7 + f} {d == (x as u16 + 10) as u8} {j == ~x}");
}
