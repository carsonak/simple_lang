//@ rule: trap.text
//@ trap: RT0020
fun main() {
    const s = "héllo";
    var at: usize = 1;
    println(s[..at]);
    at += 1;
    println(s[at..]);
}
