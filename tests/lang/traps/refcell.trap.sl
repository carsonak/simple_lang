//@ rule: trap.refcell
//@ trap: RT0013
import std.core;
fun main() {
    const c = core.RefCell(1);
    const a = c.borrow();
    const w = c.borrow_mut();
    println(f"{a.get().* + w.get().*}");
}
