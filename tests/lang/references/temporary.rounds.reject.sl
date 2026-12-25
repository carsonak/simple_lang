//@ rule: ref.outlive
// Each round of a loop puts its temporaries where those of the last round were.
import std.collections;
struct P { x: i64; }
fun sum(all: []i64) -> i64 { var n = 0; for x <- all { n += x; } return n; }
fun lists() {
    var kept = collections.Vec![[]i64]();
    for i <- 0..3 { kept.push([i, i + 10][..]); } //~ S0041
    println(kept[0][0]); //~ S0041
}
fun structs() {
    var last = P.{ x: 0 }.&;
    for i <- 0..3 {
        println(last.x); //~ S0041
        last = P.{ x: i }.&;
    }
}
fun numbers() {
    var kept = collections.Vec![*i64]();
    for i <- 0..3 { kept.push((i * 2).&); } //~ S0041
    println(kept[0].*); //~ S0041
}
fun tasks() {
    var kept = collections.Vec![Task![i64]]();
    for i <- 0..3 { kept.push(cor sum([i, i, i])); } //~ S0041
    for t <- move kept { println(wait t); } //~ S0041
}
