//@ rule: ref.region_closure
import std.collections;
fun make() -> fun() -> usize {
    var v = collections.Vec![i64]();
    v.push(1);
    return fun[move v]() -> usize { return v.len(); };
}
fun main() {
    var late: fun() -> usize = fun() -> usize { return 0; };
    region {
        var inner = collections.Vec![i64]();
        inner.push(1);
        late = fun[move inner]() -> usize { return inner.len(); };
    }
    _ = late(); //~ S0041
    var other: fun() -> usize = fun() -> usize { return 0; };
    region { other = make(); }
    _ = other(); //~ S0041
}
