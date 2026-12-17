//@ rule: ref.change
// What a reference leads to may hold references itself. They must be valid
// whenever something can read them on that way.
import std.collections;
import std.io;

fun first(all: *collections.Vec![str]) -> str { return all.as_slice()[0]; }
fun show(all: *collections.Vec![str]) { println(all.as_slice()[0]); }

fun list(a: str) -> collections.Vec![str] {
    var all = collections.Vec![str]();
    all.push(a);
    return all;
}

fun through_closure() {
    var text = String("a");
    var all = list(text.as_str());
    const read = fun[all.&mut]() -> str { all.push("b"); return first(all as *collections.Vec![str]); };
    text.push_str("b");
    println(read()); //~ S0042
}

fun through_silent_closure() {
    var text = String("a");
    var all = list(text.as_str());
    const read = fun[all.&]() { show(all); };
    text.push_str("b");
    read(); //~ S0042
}

fun given_by_closure() {
    var text = String("a");
    var all = list(text.as_str());
    const view = fun[all.&mut]() -> str { all.push("b"); return first(all as *collections.Vec![str]); }();
    text.push_str("b");
    println(view); //~ S0042
}

fun through_pointer() {
    var text = String("a");
    var all = list(text.as_str());
    const p = all.&;
    text.push_str("b");
    show(p); //~ S0042
}

fun in_text() {
    var text = String("a");
    const views = [text.as_str()];
    const p = views.&;
    text = String("b");
    println(f"{p.*[0]}"); //~ S0042
}

fun in_comparison() {
    var text = String("a");
    const views = (text.as_str(), 1);
    const p = views.&;
    text.clear();
    if p.0 == "a" { println("a"); } //~ S0042
}

fun main() {}
