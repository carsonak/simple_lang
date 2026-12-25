//@ rule: ref.coroutine_region
// Two coroutines must not take memory from one region at the same time.
import std.collections;
struct Holder { r: *mut Region; }
fun make(n: i64) -> collections.Vec![i64] { return collections.Vec.from([n]); }
fun use(r: *mut Region) { _ = r.alloc(1); }
fun use_held(h: Holder) { _ = h.r.alloc(1); }
fun call(f: fun()) { f(); }
fun grow_all(all: *mut collections.Vec![*mut collections.Vec![i64]]) { _ = all.len(); }
fun main() {
    region r {
        const a = cor make@(region: r)(1); //~ S0043
        _ = wait a;
        const b = cor use(r); //~ S0043
        wait b;
        const c = cor use_held(Holder.{ r: r }); //~ S0043
        wait c;
        var v = collections.Vec![i64]();
        const push = fun[v.&mut]() { v.push(1); };
        const d = cor push(); //~ S0043
        wait d;
        const e = cor call(push); //~ S0043
        wait e;
        var several = collections.Vec![*mut collections.Vec![i64]]();
        several.push(v.&mut);
        const g = cor grow_all(several.&mut); //~ S0043
        wait g;
        const h = cor fun[several.&mut]() { grow_all(several); }(); //~ S0043
        wait h;
    }
}
