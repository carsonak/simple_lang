//@ rule: ref.coroutine
//@ rule: share.cell
//@ rule: share.coroutines
import std.core;
import std.sync;
fun bump(c: sync.Arc![core.Cell![i64]]) { c.set(1); }
fun main() {
    const a = sync.Arc(core.Cell(0));
    cor bump(a.dup()); //~ S0043
    const ch = Chan![core.Rc![i64]](cap: 1);
    const rc = core.Rc(1);
    ch <- rc.dup(); //~ S0043
    select { ch <- rc.dup() { println("sent"); } } //~ S0043
}
