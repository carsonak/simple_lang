//@ rule: generic.infer
import std.core;
fun make![T]() -> core.Option![T] { return core.Option.None; }
fun f() {
    const a: core.Option![i64] = core.Option.None;
    const b = core.Option![i64].None;
    const c = make![i64]();
}
