//@ rule: type.text_cut
//@ trap: RT0020
fun main() {
    const s = "aé€";
    println(s[0..2]);
}
