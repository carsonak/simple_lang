//@ rule: ref.coroutine
//@ rule: share.cell
import std.core;
fun set(p: *mut i64) { p.* = 1; }
fun read(p: *i64) -> i64 { return p.*; }
fun cell(c: core.Rc![i64]) {}
fun f() {
    var x = 4;
    const t = cor set(x.&mut);
    const u = cor set(x.&mut); //~ S0043
    wait t;
    wait u;
    const v = cor read(x.&);
    x = 5;                     //~ S0043
    _ = wait v;
    cor cell(core.Rc(1));      //~ S0043
}
