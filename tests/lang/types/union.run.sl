//@ rule: union.value
//@ rule: match.type
fun show(u: Union![i64, str]) -> i64 { return match u { n: i64 => n, s: str => s.len() as i64 }; }
fun main() {
    println(f"{show(4)} {show("abc")}");
    const a: Any = "x";
    if const s: str = a { println(f"str {s}"); }
    if const _n: i64 = a { println("never"); } else { println("no i64"); }
}
