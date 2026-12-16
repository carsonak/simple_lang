//@ rule: syntax.recovery
// A keyword at the start of a line, where a name belongs. The parser once read
// it again without end.
struct S { a: i64; b: i64; }
enum E {
    A,
    const, //~ P0001
    B,
}
fun f(n: i64) {
    const c = S.{ a: 1,
        const: 3, //~ P0001
        b: 2 };
    const d = match n {
        1 => 2,
        return => 3, //~ P0007
        _ => 4,
    };
    h(1 2); //~ P0001
}
