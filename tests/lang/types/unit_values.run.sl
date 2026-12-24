//@ rule: type.zero
// A `()` takes no memory, wherever it is put.
import std.collections;
import std.core;
import std.sync;
fun same![T](x: T) -> T { return move x; }
fun main() {
    const list = [same(()), (), same(())];
    const pair = (same(()), 7);
    const shared = sync.Arc(same(()));
    const boxed = core.Owned(same(()));
    var all = collections.Vec![()]();
    all.push(());
    all.push(same(()));
    println(f"{list.len()} {pair.1} {shared.strong_count()} {all.len()}");
    _ = boxed;
}
