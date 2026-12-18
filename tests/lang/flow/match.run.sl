//@ rule: match.exhaustive
//@ rule: match.pattern
//@ rule: match.payload
enum E { A, B(i64, str), C(i64) }
fun e(x: E) -> str { return match x { E.A => "a", E.B(_, s) => s, E.C(_) => "c" }; }
fun n(x: i64) -> str { return match x { -1 => "minus", 0 => "zero", _ => "many" }; }
fun b(x: bool) -> i64 { return match x { true => 1, false => 0 }; }
fun s(x: str) -> i64 { return match x { "one" => 1, _ => 0 }; }
fun main() { println(f"{e(E.A)} {e(E.B(1, "b"))} {e(E.C(1))} {n(-1)} {n(0)} {n(9)} {b(true)} {s("one")} {s("")}"); }
