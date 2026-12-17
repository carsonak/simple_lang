//@ rule: type.string
fun length(s: str) -> usize { return s.len(); }
fun main() {
    var s = String("ab");
    s.push_str("cd");
    s.push_char('é');
    println(f"{s} {length(s as str)} {s == "abcdé"} {String().len()}");
    match s { "abcdé" => { println("matched"); } _ => {} }
    s.clear();
    println(f"{s.len()}");
}
