//@ rule: number.bits
//@ matrix: level=O0,O3
// Widths that are no power of two, also above 128 bits, and counts below zero.
fun main() {
    const small: i6 = 1;
    println(f"{small.rotl(-1)} {small.rotl(7)} {small.rotr(1)} {small.rotl(0)}");
    const seven: u7 = 0b1000001;
    println(f"{seven.rotl(1)} {seven.rotr(1)} {seven.rotl(70)} {seven.rotl(127)}");
    show_wide(1, 193);
    show_wide(5, -1);
    const largest: u257 = (1 << 256) | 1;
    println(f"{largest.rotl(1)} {largest.rotr(1) == (1 << 255) | (1 << 256)}");
    const odd: i129 = -2;
    println(f"{odd.rotr(1) == odd.rotl(128)} {odd.rotr(1) == (1 << 127) - 1 + (1 << 127)}");
}
fun show_wide(x: i192, n: i192) {
    println(f"{x.rotl(n)} {x.rotr(n)} {x.rotl(n).rotr(n)} {x.rotl(-n) == x.rotr(n)}");
}
