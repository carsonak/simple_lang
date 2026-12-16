//@ rule: trap.region
import std.collections;
fun main() {
    var outer: collections.Vec![collections.Vec![i64]];
    region {
        var inner = collections.Vec![i64]();
        inner.push(1);
        outer.push(move inner); // copies its memory out of the region
    }
    match outer.get_mut(0) {
        Option.Some(v) => { v.push(2); println(f"{v.len()}"); }
        Option.None => {}
    }
}
