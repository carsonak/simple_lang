//@ rule: ref.change
import std.collections;

fun main() {
    var all = collections.Vec![str]();
    all.push("a");
    all.push("b");
    // No round follows the change.
    for item <- all[..] {
        println(item);
        all.clear();
        break;
    }
    // Each loop makes its slice again.
    for _round <- 0..2 {
        for item <- all[..] { println(item); }
        all.push("c");
    }
    // An index refers to nothing.
    for i <- 0..all.len() { all[i] = "d"; }
}
