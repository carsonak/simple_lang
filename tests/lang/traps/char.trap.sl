//@ rule: trap.char
//@ trap: RT0021
fun main() {
    var n: u32 = 0xD7FF;
    println((n as char) as u32);
    n += 1;
    println((n as char) as u32);
}
