//@ rule: number.bits
fun main() {
    const x: u32 = 0x12345678;
    println(f"{x.rotl(4)} {x.rotr(4)} {x.rotl(32)} {x.rotr(0)}");
    const b: u8 = 0b1001_0011;
    println(f"{b.rotl(1)} {b.rotr(1)}");
}
