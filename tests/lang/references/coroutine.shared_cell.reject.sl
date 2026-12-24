//@ rule: ref.coroutine
//@ rule: share.cell
import std.core;
import std.sync;
fun bump(c: sync.Arc![core.Cell![i64]]) { c.set(1); }
fun main() {
    const a = sync.Arc(core.Cell(0));
    cor bump(a.dup()); //~ S0043
}
