//@ rule: ref.operators
// `**` starts two pointer types here, and is a power elsewhere.
fun length(s: **str) -> usize { return s.*.*.len(); }
fun read(p: **mut i64) -> i64 { return p.*.* ** 2; }
fun add(p: *mut *mut i64) { p.*.* += 2 ** 3; }
fun inner(p: *mut *i64, q: *i64) -> i64 { p.* = q; return p.*.*; }
fun main() {
    const s = "abc";
    const p = s.&;
    println(f"{length(p.&)}");
}
