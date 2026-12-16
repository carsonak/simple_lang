//@ rule: trap.slice
//@ trap: RT0011
fun cut(a: []i64, from: usize, to: usize) -> usize { return a[from..to].len(); }
fun main() {
    const a: [3]i64 = [1, 2, 3];
    println(f"{cut(a[..], 1, 4)}");
}
