//@ rule: syntax.recovery
// Each mistake gives one error, and what follows it is still checked.
struct S {
    a: i64;
    b i64; //~ P0001
    c: i64;
    d: ; //~ P0004
}
enum E {
    A,
    1, //~ P0001
    B,
}
fun f(a: 1) { //~ P0004
    const b = (1 + 2; //~ P0001
    if a == ) { //~ P0009
        return ); //~ P0009
    }
    const c = match a {
        + => 1, //~ P0007
        2 => ], //~ P0009
        _ => 3,
    };
    const d = S.{
        a: 1,
        +: 2, //~ P0001
        c: *, //~ P0009
    };
    for var i = ]; i < 3; i += 1 { g(); } //~ P0009
    g(;) //~ P0009
}

fun g() {
    h(1 2); //~ P0001
}
