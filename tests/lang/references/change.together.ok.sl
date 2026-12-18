//@ rule: ref.change
import std.collections;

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
    text = { const longer = String(text[..]); yield longer; };
    const views = [text[..], { const n = text.len(); yield if n > 0 { yield "y"; } else { yield "z"; }; }];
    println(views[0]);
    const view = text[..];
    const show = fun[view, text.&]() { println(view); println(text[..]); };
    show();
}
