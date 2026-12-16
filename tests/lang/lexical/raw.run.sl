//@ rule: lex.raw
//@ exit: 11
fun main() -> i64 {
    const a = r"\n";
    const b = r#"say "hi"\"#;
    return (a.len() + b.len()) as i64;
}
