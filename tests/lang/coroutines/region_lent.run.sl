//@ rule: ref.coroutine_region
// What a task is lent leaves the region, so that both sides can take memory at the same time.
import std.collections;
import std.sync;
type Numbers = collections.Vec![i64];
const COUNT = 2000;
fun grow(v: *mut Numbers, n: i64) { for _ <- 0..COUNT { v.push(n); } }
fun all(v: *Numbers, n: i64) -> bool {
    for x <- v.* { if x != n { return false; } }
    return v.len() == COUNT as usize;
}
@[coroutines(any)]
interface Growing { fun grow_by(self: *mut Self, n: i64); }
struct Pair {
    left: Numbers;
    right: collections.HashMap![i64, String];
    fun grow_by(self: *mut Self, n: i64) {
        grow(self.left.&mut, n);
        for i <- 0..COUNT { _ = self.right.insert(i, f"{i}"); }
    }
}
struct Lent { to: *mut Numbers; n: i64; }
fun grow_lent(l: Lent) { grow(l.to, l.n); }
fun grow_each(all: []mut Numbers, n: i64) { for i <- 0..all.len() { grow(all[i].&mut, n); } }
fun grow_any(g: *mut Growing) { g.grow_by(5); }
fun grow_locked(m: *sync.Mutex![Numbers]) { for _ <- 0..COUNT { m.lock().push(6); } }
fun sum(v: *Numbers) -> i64 { var s = 0; for x <- v.* { s += x; } return s; }

// The caller's lists may be in a region, which this cannot know.
fun both(a: *mut Numbers, b: *mut Numbers) {
    const t = cor grow(a, 1);
    const u = cor grow(b, 2);
    wait t;
    wait u;
}
// Lists of the region that the caller lends.
fun inside() -> bool {
    var a = Numbers();
    var b = Numbers();
    both(a.&mut, b.&mut);
    return all(a.&, 1) and all(b.&, 2);
}
fun main() {
    region r {
        var a = Numbers();
        var b = Numbers();
        both(a.&mut, b.&mut);
        println(f"{all(a.&, 1)} {all(b.&, 2)} {inside@(region: r)()}");

        var own = Numbers();
        var lent = Numbers();
        const t1 = cor grow_lent(Lent.{ to: lent.&mut, n: 3 });
        grow(own.&mut, 9);
        wait t1;
        println(f"{all(own.&, 9)} {all(lent.&, 3)}");

        var several = [Numbers(), Numbers()];
        var more = Numbers();
        const t2 = cor grow_each(several[..], 4);
        grow(more.&mut, 9);
        wait t2;
        println(f"{all(several[0].&, 4)} {all(several[1].&, 4)} {all(more.&, 9)}");

        var pair = Pair.{ left: Numbers(), right: collections.HashMap![i64, String]() };
        var next = Numbers();
        const t3 = cor grow_any(pair.&mut as *mut Growing);
        grow(next.&mut, 9);
        wait t3;
        println(f"{all(pair.left.&, 5)} {pair.right.len()} {all(next.&, 9)}");

        const locked = sync.Mutex(Numbers());
        var last = Numbers();
        const t4 = cor grow_locked(locked.&);
        grow(last.&mut, 9);
        wait t4;
        const now = locked.lock();
        println(f"{all(now.*.&, 6)} {all(last.&, 9)}");

        var captured = Numbers();
        var end = Numbers();
        const t5 = cor fun[captured.&mut]() { grow(captured, 7); }();
        grow(end.&mut, 9);
        wait t5;
        println(f"{all(captured.&, 7)} {all(end.&, 9)}");

        // Reading needs no copy, and several tasks may do it.
        const s1 = cor sum(end.&);
        const s2 = cor sum(end.&);
        println(f"{wait s1} {wait s2}");
    }
}
