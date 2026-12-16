//@ rule: ref.cell
import std.core;
fun main() {
    const inner = String("inner");
    const a = core.Rc(core.Cell("none"));
    {
        const b = a.clone();
        b.get().set(inner.as_str());
    }
    println(a.get().get());
}
