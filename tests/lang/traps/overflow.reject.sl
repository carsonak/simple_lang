//@ rule: trap.overflow
const large: u8 = 250 + 10;  //~ S0004
fun main() {
    const x: i8 = 128;       //~ S0004
    println(f"{large} {x}");
}
