//@ rule: ref.closure
import std.collections as col;
fun f() -> fun() -> usize { const s = String("a"); return fun[move s]() -> usize { return s.len(); }; }
fun add(p: *mut col.Vec![i64]) -> fun(i64) -> []i64 { return fun[p](n: i64) -> []i64 { p.push(n); return p.as_slice(); }; }
fun keep(v: *mut col.Vec![String]) -> fun(str) { return fun[v](s: str) { v.push(String(s)); }; }
fun main() {
    var s = String("text");
    {
        const clear = fun[s.&mut]() { s.clear(); };
        clear();
        clear();
    }
    println(s.as_str());
    var v: col.Vec![i64];
    const grow = add(v.&mut);
    println(f"{grow(1)[0]}");
    println(f"{grow(2)[0]}");
}
