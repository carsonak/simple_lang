//@ rule: drop.structural
//@ rule: move.match
struct D { id: i64; fun drop(self: *mut Self) {} }
fun f(d: D, o: Option![D]) {
    var e = D.{ id: 1 };
    e.drop(); //~ S0026
    match o { Option.Some(x) => { const y = move x; } Option.None => {} } //~ S0024
}
