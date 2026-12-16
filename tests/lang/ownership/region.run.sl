//@ rule: region.move_out
import std.collections;
fun main() {
    const v = region { var w = collections.Vec![String](); w.push(f"{1 + 1}"); yield w; };
    var s = String();
    region { const t = f"{v.len()}"; s = move t; }
    println(f"{s} {v.as_slice()[0]}");
}
