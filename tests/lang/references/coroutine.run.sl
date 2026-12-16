//@ rule: ref.coroutine
//@ rule: share.cell
import std.core;
import std.sync;
fun read(p: *i64) -> i64 { return p.*; }
fun add(m: core.Arc![sync.Mutex![i64]]) { var g = m.get().lock(); g.get_mut().* += 1; }
fun main() {
    const x = 4;
    const a = cor read(x.&); const b = cor read(x.&);
    const m = core.Arc(sync.Mutex(0));
    const t = cor add(m.clone()); const u = cor add(m.clone());
    wait t; wait u;
    const c = core.Cell(1); const p = c.&; p.set(5);
    println(f"{wait a + wait b} {m.get().lock().get().*} {c.get()}");
}
