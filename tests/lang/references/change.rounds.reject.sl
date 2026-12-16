//@ rule: ref.change
import std.collections;
fun main() {
    const first = String("first");
    var text = String("second");
    var a = first.as_str();
    var b = first.as_str();
    var c = first.as_str();
    // Three rounds bring the reference into 'c'.
    for i <- 0..3 { c = b; b = a; a = text.as_str(); }
    text.clear();
    println(c); //~ S0042
    var log = 0;
    var all = collections.Vec![*mut i64]();
    for i <- 0..3 { all.push(log.&mut); } //~ S0042
    println(f"{all.len()}"); //~ S0042
}
