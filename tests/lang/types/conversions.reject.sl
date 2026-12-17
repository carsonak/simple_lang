//@ rule: type.lend
import std.collections;
fun length(s: str) -> usize { return s.len(); }
fun sum(xs: []i64) -> i64 { var t = 0; for x <- xs { t += x; } return t; }
fun clear(xs: []mut i64) { xs[0] = 0; }
fun read(p: *i64) -> i64 { return p.*; }
fun pass(xs: []mut i64) -> i64 { return sum(xs); } //~ S0010
fun text() -> str { return f"{1}"; } //~ S0010
fun gone() -> str { return f"{1}" as str; } //~ S0041
struct Name { text: str; }
fun main() {
    const s = String("a");
    println(length(s)); //~ S0010
    const name = Name.{ text: s }; //~ S0010
    var part: str = "b";
    part = s; //~ S0010
    var a = [5, 6];
    println(sum(a)); //~ S0010
    var n = 3;
    const p = n.&mut;
    println(read(p)); //~ S0010
    const r: *i64 = p; //~ S0010
    const fixed = [1, 2];
    clear(fixed as []mut i64); //~ S0005
    const few = collections.Vec.from([7, 8]);
    clear(few as []mut i64); //~ S0005
    clear(a[..] as []i64 as []mut i64); //~ S0034
    println((s as []mut u8).len()); //~ S0034
    const kept = f"{2}" as str;
    println(kept); //~ S0041
}
