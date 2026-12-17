//@ rule: ref.signature
import std.collections as col;
fun fill![T](all: *mut col.Vec![T], make: fun() -> T) { all.push(make()); }
fun other![T](all: *mut col.Vec![fun() -> T], make: fun() -> T) { all.push(make); }
fun main() {
    var names: col.Vec![str];
    {
        const kept = String("c");
        fill(names.&mut, fun[kept.&]() -> str { return kept.as_str(); });
    }
    println(names[0]); //~ S0041
    var makers: col.Vec![fun() -> i64];
    {
        const kept = String("c");
        other(makers.&mut, fun[kept.&]() -> i64 { return kept.len() as i64; });
    }
    println(makers[0]()); //~ S0041
}
