//@ rule: ref.outlive
import std.collections;
fun sum(all: []i64) -> i64 { var n = 0; for x <- all { n += x; } return n; }
fun sum_own(all: [3]i64) -> i64 { return sum(all[..]); }
fun main() {
    // To the end of its round it is there.
    var last: []i64 = [];
    for i <- 0..3 {
        last = [i, i + 10];
        println(sum(last) + sum([i, i]));
        if i == 1 { break; }
    }
    var kept = collections.Vec![Task![i64]]();
    for i <- 0..3 { kept.push(cor sum_own([i, i, i])); }
    for t <- move kept { println(wait t); }
}
