//@ rule: ref.cell
import std.core;
fun main() {
    const a = core.Rc(core.Cell("none"));
    {
        const b = a.dup();
        const inner = String("inner");
        b.set(inner[..]);
    }
    println(a.get()); //~ S0041
}
