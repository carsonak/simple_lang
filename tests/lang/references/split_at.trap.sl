//@ rule: ref.split
//@ trap: RT0011
fun main() {
    const a = [1, 2, 3];
    var n: usize = 3;
    n += 1;
    const (left, _right) = a[..].split_at(n);
    println(left.len());
}
