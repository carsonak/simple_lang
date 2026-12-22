//@ rule: type.zero
import std.collections;
struct P { x: i64; name: str; }
struct C { v: i64; fun new(v: i64 = 5) -> Self { return C.{ v: v }; } }
struct Holder { c: C; counts: collections.HashMap![str, i64]; text: String; next: Option![*Holder]; }
struct Pair![A, B] { a: A; b: B; }
enum Color { Red, Mixed(i64), }
enum Nested { First, Deep(Color), }
type Ids = collections.Vec![i64];
fun zero![T]() -> T { return T(); }
fun send(to: Chan![i64], value: i64) { to <- value; }
fun main() {
    var n: i64; var p: P; var v: collections.Vec![i64]; var c: C; var a: [3]u8;
    println(f"{n} {p.x} '{p.name}' {v.len()} {c.v} {a[2]}");
    println(f"{P().x} '{P().name}' {Ids().len()} {C().v} {C(v: 7).v}");

    // Parts with a constructor are made by it, each its own.
    var h: Holder;
    _ = h.counts.insert("a", 1);
    h.text.push_str("text");
    println(f"{h.c.v} {h.counts.len()} {h.text} {h.next.is_none()}");
    var many: [3]Holder;
    _ = many[0].counts.insert("a", 1);
    println(f"{many[0].counts.len()} {many[1].counts.len()} {many[2].c.v}");

    const pair = Pair![i64, C]();
    println(f"{pair.a} {pair.b.v} {zero![i64]()} {zero![C]().v}");
    var color: Color; var nested: Nested;
    println(f"{color} {Color()} {nested} {Option![i64]()}");
    var big: bigint; var ratio: bigrat; var real: bigfloat; var text: String;
    println(f"{big + 1} {ratio} {real} '{text}'");
    // It holds nothing: whoever sends waits for whoever receives.
    var channel: Chan![i64]; const sent = cor send(channel, 3);
    println(f"{<-channel}"); wait sent;
    const t = (C(), 1);
    println(f"{t.0.v}");
}
