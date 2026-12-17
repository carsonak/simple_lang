//@ rule: ref.signature
import std.collections as col;
fun each![T](all: *mut col.Vec![T], keep: fun(*T) -> bool) { if keep(all[0].&) { all.clear(); } }
fun fill![T](all: *mut col.Vec![T], make: fun() -> T) { all.push(make()); }
fun main() {
    var names: col.Vec![str];
    names.push("a");
    {
        const wanted = String("b");
        // It returns a bool, so `names` cannot get what it has captured.
        each(names.&mut, fun[wanted.&](x: *str) -> bool { return x.* == wanted.as_str(); });
    }
    println(names[0]);
    const kept = String("c");
    fill(names.&mut, fun[kept.&]() -> str { return kept.as_str(); });
    println(names[1]);
}
struct Table![T] { rows: col.Vec![T]; fun order(self: *mut Self, cmp: fun(*T, *T) -> Ordering) { arrange(self.rows.&mut, cmp); } }
fun arrange![T](rows: *mut col.Vec![T], cmp: fun(*T, *T) -> Ordering) { col.sort_by(rows[..], cmp); }
fun table(t: *mut Table![str], cmp: fun(*str, *str) -> Ordering) { t.order(cmp); }
