//@ rule: type.zero
import std.collections;
struct P { x: i64; name: str; }
struct C { v: i64; fun new(v: i64 = 5) -> Self { return C.{ v: v }; } }
fun main() {
    var n: i64; var p: P; var v: collections.Vec![i64]; var c: C; var a: [3]u8;
    println(f"{n} {p.x} '{p.name}' {v.len()} {c.v} {a[2]}");
}
