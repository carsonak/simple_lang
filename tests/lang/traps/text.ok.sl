//@ rule: trap.text
fun main() {
    const s = "héllo";
    var at: usize = 1;
    println(s[..at]);
    at += 2;
    println(s[at..]);
}
