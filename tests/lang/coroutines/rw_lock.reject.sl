//@ rule: coroutine.value
//@ rule: share.cell
import std.core;
import std.sync;
fun bump(l: *sync.RwLock![core.Cell![i64]]) { l.read().set(1); }
fun main() {
    const lock = sync.RwLock(core.Cell(0));
    const t = cor bump(lock.&); //~ S0043
    wait t;

    const number = sync.RwLock(1);
    number.read().* = 2; //~ S0005
}
