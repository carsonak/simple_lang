//@ rule: move.use_after
//@ rule: move.borrowed
//@ rule: move.shared
fun take(s: String) -> usize { return s.len(); }
struct P { name: String; }
fun main() {
    var s = String("abc");
    print(f"{take(move s)} ");
    s = String("de");
    print(f"{take(move s)} ");
    const p = P.{ name: String("xyz") };
    print(f"{p.name.&.len()} ");
    const a: bigint = 5; const b = a; const c = a;
    println(f"{a + b + c}");
}
