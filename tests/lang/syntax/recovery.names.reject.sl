//@ rule: syntax.recovery
import std.core;
// What depends on a mistake is not another one.
fun f() {
    const o = missing();                                            //~ S0006
    match o { Option.Some(x) => { _ = x + 1; } Option.None => {} }
    if const Option.Some(y) = o { _ = y; }
    const c = core.Cell(missing());                                 //~ S0006
    const d: core.Cell![i64] = core.Cell(o);
}
