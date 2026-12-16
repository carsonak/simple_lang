//@ rule: trap.refcell
//@ trap: RT0013
import std.core;
fun main() {
    const c = core.RefCell(1);
    const w = c.borrow_mut();
    const a = c.borrow();
    println(f"{a.get().* + w.get().*}");
}
