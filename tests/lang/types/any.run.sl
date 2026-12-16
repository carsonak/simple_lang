//@ rule: any.value
fun name(a: Any) -> str { return match a { n: i64 => "i64", s: str => "str", _ => "other" }; }
fun main() { println(f"{name(1)} {name("a")} {name(1.5)} {name((1, 2))}"); }
