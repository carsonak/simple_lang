//@ rule: type.index
fun main() {
    const text = "ab";
    const list = [1, 2, 3];
    const part = list[1..];
    var task = cor work();
    const t = text.&;
    const l = list.&;
    const p = part.&;
    println(f"{t.len()} {(t.* as []u8)[0]} {t[1..]} {l.len()} {l[0]} {p.len()} {p[1]} {wait task}");
}
fun work() -> i64 { return 4; }
