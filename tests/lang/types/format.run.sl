//@ rule: format.value
// Every value can be shown, whatever its type.
import std.collections;
struct P { x: i64; name: str; }
struct Empty {}
struct Own { x: i64; fun fmt(self: *Self, buf: *mut FmtBuf) { buf.write_str(f"own {self.x}" as str); } }
packed struct Tight { a: u8; b: u32; }
enum E { A, B(i64, str), C(P) }
fun twice(x: i64) -> i64 { return 2 * x; }
fun main() {
    const u: Union![i64, str] = "a";
    const v: Union![i64, P] = P.{ x: 1, name: "n" };
    println(f"{u} {u:r} {v} {(u, 1)}");
    const a: Any = "a"; const b: Any = (1, "a"); const c: Any = 1.5; const d: Any = b;
    println(f"{a} {a:r} {b} {c} {(d, a)}");
    var xs = [1, 2, 3];
    println(f"{xs} {xs[1..]} {xs[..0]} {["a", "b"]}");
    println(f"{P.{ x: 1, name: "n" }} {Empty.{}} {E.A} {E.B(1, "b")} {E.C(P.{ x: 2, name: "m" })}");
    println(f"{Own.{ x: 1 }} {Own.{ x: 1 }:r} {Tight.{ a: 1, b: 2 }} {(1, 'c', true, ())}");
    println(f"{twice} {Chan![i64](cap: 1)}");
}
