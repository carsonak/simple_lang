//@ rule: generic.infer
import std.core;
fun make![T]() -> core.Option![T] { return core.Option.None; }
fun f() {
    const b = core.Option.None; //~ S0022
    const c = make();           //~ S0022
    const d = make;             //~ S0022
}
