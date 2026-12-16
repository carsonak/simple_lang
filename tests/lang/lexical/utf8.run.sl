//@ rule: lex.utf8
fun main() {
    const a = "\xC3\xA9";
    const b: []u8 = b"\xFF\x00";
    println(f"{a} {b.len()} {b[0]}");
}
