//@ rule: syntax.recovery
import std.core;
// What depends on a mistake is not another one.
fun f() {
    const o = missing();                                            //~ S0006
    match o { core.Option.Some(x) => { _ = x + 1; } core.Option.None => {} }
    if const core.Option.Some(y) = o { _ = y; }
    const c = core.Cell(missing());                                 //~ S0006
    const d: core.Cell![i64] = core.Cell(o);
}
