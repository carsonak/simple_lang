//@ rule: ref.change
import std.collections;
fun f(v: *mut collections.Vec![i64]) {
    match v.get(0) { Option.Some(p) => { _ = p.*; } Option.None => {} }
    v.push(v.len() as i64);
}
fun g() -> i64 { var x = 1; const p = x.&; const y = p.*; x = 2; return y; }
