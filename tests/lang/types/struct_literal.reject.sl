//@ rule: struct.literal
struct P { x: i64; y: i64; }
fun f() {
    const a = P.{ x: 1 };             //~ S0017
    const b = P.{ x: 1, y: 2, z: 3 }; //~ S0017
    const c = P.{ x: 1, x: 2, y: 3 }; //~ S0017
}
