//@ rule: trap.index
//@ trap: RT0010
fun set(a: *mut [3]i64, i: i64) { a.*[i] = 1; }
fun main() {
    var a: [3]i64 = [1, 2, 3];
    set(a.&mut, -1);
}
