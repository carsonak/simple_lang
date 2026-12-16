//@ rule: ref.change
import std.collections;
import std.io;

struct Seen { count: usize; all: *mut collections.Vec![str]; }

fun main() {
    var all = collections.Vec![str]();
    // Reading the length does not keep anything lent.
    const seen = Seen.{ count: all.len(), all: all.&mut };
    seen.all.push("a");
    println(f"{seen.count}");
    const late = (all.&mut, all.len());
    late.0.push("b");
    var text = String("x");
    text = { const longer = String(text.as_str()); yield longer; };
    const views = [text.as_str(), { const n = text.len(); yield if n > 0 { yield "y"; } else { yield "z"; }; }];
    println(views[0]);
    const view = text.as_str();
    const show = fun[view, text.&]() { println(view); println(text.as_str()); };
    show();
}
