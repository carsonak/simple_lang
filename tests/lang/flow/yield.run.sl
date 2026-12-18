//@ rule: flow.yield
//@ rule: flow.yield_outside
fun main() {
    const a = if ON { yield 1; } else { yield 2; };
    const b = :outer { if a == 1 { yield :outer 5; } yield 6; };
    const c = match b { 5 => "five", _ => "other" };
    println(f"{a} {b} {c}");
}
const ON = true;
