//@ rule: op.compare
// The first value that differs decides, whatever the lengths are.
fun show(a: []i64, b: []i64) { println(f"{a < b} {a > b} {a == b} {a <=> b}"); }
fun main() {
    show([2], [1, 1]);
    show([1, 1], [2]);
    show([1], [1, 1]);
    show([1, 2, 3], [1, 2, 3]);
    const none: [0]i64 = [];
    show(none[..], [-1]);
    println(f"{"b" < "aa"} {"a" < "aa"}");
}
