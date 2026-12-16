//@ rule: lex.escape
//@ exit: 8
fun main() -> i64 {
    const s = "\n\t\r\0\\\"\x41\u{42}";
    return s.len() as i64;
}
