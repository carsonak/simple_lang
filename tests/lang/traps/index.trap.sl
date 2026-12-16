//@ rule: trap.index
//@ trap: RT0010
fun at(a: []i64, i: usize) -> i64 { return a[i]; }
fun main() {
    const a: [3]i64 = [1, 2, 3];
    println(f"{at(a[..], 3)}");
}
