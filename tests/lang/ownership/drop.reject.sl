//@ rule: drop.structural
//@ rule: move.match
import std.core;
struct D { id: i64; fun drop(self: *mut Self) {} }
fun f(d: D, o: core.Option![D]) {
    var e = D.{ id: 1 };
    e.drop(); //~ S0026
    match o { core.Option.Some(x) => { const y = move x; } core.Option.None => {} } //~ S0024
}
