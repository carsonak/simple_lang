//@ rule: trap.assert
import std.collections;
fun main() {
    const s = String("ab");
    assert(s == "ab");
    assert(s.len() == 2 and s != "b");
    assert(1.5 < 2.0);
    assert(true);
    assert(0x1ffffffffffffffffffff > 7 as bigint);
    var v = collections.Vec![i64]();
    v.push(1);
    assert(v.len() == 1);
    println("all true");
}
