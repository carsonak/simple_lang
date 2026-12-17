//@ rule: trap.text
//@ trap: RT0020
//@ flags: -O2
fun cut(s: String, to: usize) -> String { return String(s[0..to]); }
fun main() { println(cut(String("a€"), 3)); }
