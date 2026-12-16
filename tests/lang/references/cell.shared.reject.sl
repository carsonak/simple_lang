//@ rule: ref.cell
import std.core;
fun main() {
    const a = core.Rc(core.Cell("none"));
    {
        const b = a.clone();
        const inner = String("inner");
        b.get().set(inner.as_str());
    }
    println(a.get().get()); //~ S0041
}
