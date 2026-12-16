//@ rule: ref.closure
import std.collections as col;
fun f() -> fun() -> usize { const s = String("a"); return fun[s.&]() -> usize { return s.len(); }; } //~ S0041
fun add(p: *mut col.Vec![i64]) -> fun(i64) -> []i64 { return fun[p](n: i64) -> []i64 { p.push(n); return p.as_slice(); }; }
fun keep(v: *mut col.Vec![str]) -> fun(str) { return fun[v](s: str) { v.push(s); }; } //~ S0041
fun main() {
    var s = String("text");
    const clear = fun[s.&mut]() { s.clear(); };
    const view = s.as_str();
    clear(); //~ S0042
    var t = String("text");
    const wipe = fun[t.&mut]() { t.clear(); };
    wipe();
    const part = t.as_str();
    println(part);
    var v: col.Vec![i64];
    const grow = add(v.&mut);
    const first = grow(1);
    _ = grow(2);
    println(f"{first[0]} {view}"); //~ S0042
}
