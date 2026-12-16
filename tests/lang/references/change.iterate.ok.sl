//@ rule: ref.change
import std.collections;
import std.io;

fun main() {
    var all = collections.Vec![str]();
    all.push("a");
    all.push("b");
    // No round follows the change.
    for item <- all.as_slice() {
        println(item);
        all.clear();
        break;
    }
    // Each loop makes its slice again.
    for round <- 0..2 {
        for item <- all.as_slice() { println(item); }
        all.push("c");
    }
    // An index refers to nothing.
    for i <- 0..all.len() { all.set(i, "d"); }
}
