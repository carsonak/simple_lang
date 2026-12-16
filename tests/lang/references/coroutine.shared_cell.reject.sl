//@ rule: ref.coroutine
//@ rule: share.cell
import std.core;
fun bump(c: core.Arc![core.Cell![i64]]) { c.get().set(1); }
fun main() {
    const a = core.Arc(core.Cell(0));
    cor bump(a.clone()); //~ S0043
}
