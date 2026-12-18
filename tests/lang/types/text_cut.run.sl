//@ rule: type.text_cut
fun main() {
    const s = "aé€";
    println(s.get(0, 3).unwrap_or("none"));
    println(s.get(0, 2).is_none() and s.get(3, 1).is_none() and s.get(0, 7).is_none());
    println(f"{s.is_char_boundary(1)} {s.is_char_boundary(2)} {s.char_start(5)} {s.char_start(99)}");
    println(s[s.char_start(0)..s.char_start(4)]);
}
