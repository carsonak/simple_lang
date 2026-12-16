//@ rule: test.files
//@ rule: test.form
import std.core;
import std.collections as col;
fun helper() -> i64 { return hidden() + 1; }
@[test]
fun reaches_private_names() { assert(helper() == 5); }
@[test]
fun returns() -> core.Result![(), String] {
    var v: col.Vec![i64];
    v.push(area(2, 3));
    if v.len() != 1 { return core.Result.Err(f"length {v.len()}"); }
    return core.Result.Ok(());
}
@[test] @[traps("RT0010")]
fun stops() { const xs = [1]; const n = xs.len(); println(f"{xs[n]}"); }
