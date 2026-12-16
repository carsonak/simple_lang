//@ rule: ref.change
// A loop uses what it goes through until it ends.
import std.collections;
import std.io;

fun two() -> collections.Vec![str] {
    var all = collections.Vec![str]();
    all.push("a");
    all.push("b");
    return all;
}

fun replaced() {
    var all = two();
    for item <- all.as_slice() { //~ S0042
        println(item);
        all = collections.Vec![str]();
    }
}

fun grown() {
    var all = two();
    for item <- all.as_slice() { //~ S0042
        println(item);
        all.push("c");
    }
}

fun slice_in_variable() {
    var all = two();
    const items = all.as_slice();
    for item <- items { //~ S0042
        println(item);
        if item.len() > 2 { all.clear(); }
    }
}

fun array_of_views() {
    var text = String("a");
    for item <- [text.as_str(), "b"] {
        println(item); //~ S0042
        text = String("c");
    }
}

fun stored_on_the_way() {
    var views = ["a", "b"];
    for i, item <- views {
        println(item); //~ S0041
        const text = String("c");
        views[1] = text.as_str(); //~ S0041
    }
}

fun main() {}
