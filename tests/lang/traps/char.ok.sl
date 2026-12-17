//@ rule: trap.char
fun main() {
    var n: u32 = 0xD7FF;
    println((n as char) as u32);
    n += 0x801;
    println((n as char) as u32);
}
