//@ rule: const.value
// Each constant is compared with the same calculation at run time.
const KIB = 1 << 10;
const HIGH: u8 = 0xF0 | 0x05;
const LOW: u8 = ~HIGH;
const MASK: i32 = (1 << 5) - 1 & ~0b100;
const FLIP: i64 = 12 ^ 10;
const DOWN: i64 = -17 >> 2;
const QUOTIENT: i64 = -7 / 2;
const REST: i64 = -7 % 2;
fun main() {
    var one = 1; var high: u8 = 0xF0; var i: i32 = 1; var n = -17; var seven = -7;
    high = high | 5;
    println(f"{KIB} {HIGH} {LOW} {MASK} {FLIP} {DOWN} {QUOTIENT} {REST}");
    println(f"{one << 10} {high} {~high} {(i << 5) - 1 & ~0b100} {(one + 11) ^ 10} {n >> 2} {seven / 2} {seven % 2}");
    const local: [1 << 2]u8 = [0 as u8; 1 << 2];
    println(f"{local.len()}");
}
