//@ rule: trap.slice
fun cut(a: []i64, from: usize, to: usize) -> usize { return a[from..to].len(); }
fun main() {
    const a: [3]i64 = [1, 2, 3];
    println(f"{cut(a[..], 3, 3)} {cut(a[..], 0, 3)}");
}
