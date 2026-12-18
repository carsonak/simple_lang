//@ rule: type.text
fun digits(text: str) -> i64 { var n = 0; for c <- text { if c >= '0' and c <= '9' { n += 1; } } return n; }
fun main() {
    const s = String("héllo€😀");
    println(f"{s.len()} {s[0]} {s[1]} {"abc"[2]}");
    for c <- s { println(f"{c} {c as u32}"); }
    for at, _ <- s as str { println(f"{at} {s[at..]}"); }
    for _c <- "" { println("never"); }
    println(digits("a1b22"));
    println(f"{s[0..1]}|{s[1..3]}|{s[..3]}|{s[13..]}|{s[3..3]}");
    const p = s.&;
    println(p[0]);
    for c <- p { println(c); break; }
    match str.from_utf8(s as []u8) { Result.Ok(t) => println(t == s), Result.Err(e) => println(e), }
    match str.from_utf8(b"ab\xff") { Result.Ok(t) => println(t), Result.Err(e) => println(f"{e} {e.at}"), }
    match str.from_utf8(("é" as []u8)[..1]) { Result.Ok(t) => println(t), Result.Err(e) => println(e), }
    const wide: i64 = 0x1_0000_0041;
    println(f"{wide.checked_as![char]().is_some()} {0xD900.checked_as![char]().is_some()} {66.checked_as![char]().unwrap_or('?')}");
    println(f"{str.from_utf8(b"").is_ok()} {0x10FFFF as char == '\u{10FFFF}'} {200 as u8 as char}");
}
