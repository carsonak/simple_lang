//@ rule: type.lend
import std.collections;
fun length(s: str) -> usize { return s.len(); }
fun sum(xs: []i64) -> i64 { var t = 0; for x <- xs { t += x; } return t; }
fun clear(xs: []mut i64) { xs[0] = 0; }
fun read(p: *i64) -> i64 { return p.*; }
fun both(xs: []mut i64) -> i64 { clear(xs[1..]); return sum(xs as []i64) + sum(xs[..1]); }
struct Count { n: i64; fun get(self: *Self) -> i64 { return self.n; } }
fun main() {
    const s = String("héllo");
    println(f"{length(s as str)} {length(s[..])} {(s as []u8)[1]} {("ab" as []u8).len()}");
    println(length(f"{1}{2}" as str));
    var a = [5, 6];
    println(f"{sum(a as []i64)} {sum(a[..])} {sum([1, 2])} {sum([1, 2] as []i64)}");
    println(both(a as []mut i64));
    clear(a[..]);
    println(a);
    var v = collections.Vec.from([7, 8]);
    println(f"{sum(v as []i64)} {sum(v[..])}");
    clear(v as []mut i64);
    println(v[..]);
    var n = 3;
    const p = n.&mut;
    println(read(p as *i64));
    // The object of a method is lent as the method needs it.
    var c = Count.{ n: 4 };
    const q = c.&mut;
    println(q.get());
}
