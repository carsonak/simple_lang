//@ rule: ref.region_closure
import std.collections;
fun make() -> fun() -> usize {
    var v = collections.Vec![i64]();
    v.push(1);
    return fun[move v]() -> usize { return v.len(); };
}
fun main() {
    const other = make();
    region {
        var inner = collections.Vec![i64]();
        inner.push(1);
        const now = fun[move inner]() -> usize { return inner.len(); };
        println(f"{now()} {make()()}");
    }
    println(f"{other()}");
}
