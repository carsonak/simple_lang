//@ rule: ref.change
import std.collections;
import std.io;

fun show(all: *collections.Vec![str]) { println(all.as_slice()[0]); }

fun main() {
    var text = String("a");
    var all = collections.Vec![str]();
    all.push(text.as_str());
    const p = all.&;
    const read = fun[all.&]() { show(all); };
    read();
    show(p);
    // Nothing reads the old view afterwards.
    text.push_str("b");
    all = collections.Vec![str]();
    all.push(text.as_str());
    show(all.&);
    var views = ["x", "y"];
    const q = views.&mut;
    q.*[0] = "z";
    println(f"{q.*[0]} {q.*[1]}");
}
