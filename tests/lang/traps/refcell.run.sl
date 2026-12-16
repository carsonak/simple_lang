//@ rule: trap.refcell
import std.core;
fun main() {
    const c = core.RefCell(1);
    {
        var w = c.borrow_mut();
        w.value.* = 2;
    }
    const a = c.borrow();
    const b = c.borrow();
    println(f"{a.value.* + b.value.*}");
}
