//@ rule: ref.change
// Values that are made one after the other and used together: the later ones
// may not change what the earlier ones refer to.
import std.collections;
import std.io;

struct Seen { view: str; all: *mut collections.Vec![String]; }
struct Late { all: *mut collections.Vec![String]; view: str; }

fun one() -> collections.Vec![String] {
    var all = collections.Vec![String]();
    all.push(String("one"));
    return all;
}

fun in_struct() {
    var all = one();
    const seen = Seen.{ view: all.as_slice()[0].as_str(), all: all.&mut }; //~ S0042
    seen.all.clear();
    println(seen.view);
}

fun in_struct_after() {
    var all = one();
    const seen = Late.{ all: all.&mut, view: all.as_slice()[0].as_str() }; //~ S0042
    seen.all.clear();
    println(seen.view);
}

fun in_tuple() {
    var all = one();
    const seen = (all.as_slice()[0].as_str(), all.&mut); //~ S0042
    seen.1.clear();
    println(seen.0);
}

fun in_array() {
    var text = String("a");
    const both = [text.as_str(), { text = String("b"); yield "c"; }]; //~ S0042
    println(both[0]);
}

fun in_comparison() {
    var text = String("a");
    println(f"{text.as_str() == { text = String("b"); yield "c"; }}"); //~ S0042
}

fun in_index() {
    var all = one();
    println(all.as_slice()[{ all.clear(); yield 0; }].as_str()); //~ S0042
}

fun in_bounds() {
    var text = String("abc");
    println(text.as_str()[{ text.clear(); yield 1; }..2]); //~ S0042
}

fun in_capture() {
    const text = String("a");
    const view = text.as_str();
    const show = fun[view, move text]() { println(view); }; //~ S0042
    show();
}

fun in_assignment() {
    var text = String("a");
    var views = [text.as_str(), "b"];
    var all = collections.Vec![[]str]();
    all.push(views[0..2]);
    views[{ text = String("c"); yield 1; }] = text.as_str(); //~ S0042
}

fun main() {}
