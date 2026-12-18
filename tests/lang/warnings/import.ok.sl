//@ rule: warn.import
//@ flags: --deny-warnings
import std.collections;
import std.io as out;
// A use in a generic function that nothing calls counts too.
pub fun later![T](x: T) -> collections.Vec![T] {
    var v = collections.Vec![T]();
    v.push(move x);
    return move v;
}
fun main() { var o = out.stdout(); _ = o.write("used\n" as []u8); }
