//@ rule: ref.coroutine
import std.core;
fun work![T](x: T) { _ = move x; }
fun spawn![T](x: T) { cor work(move x); } //~ S0043
fun main() { const r = core.Rc(1); spawn(r.clone()); }
