//@ rule: ref.change
//@ rule: ref.coroutine
// A loop over an own list of `*mut` can change what they lead to, so nothing else reaches it.
import std.collections;
fun look(all: *[1]*mut i64) -> i64 { return all.*[0].*; }
fun look_in(all: *collections.Vec![*mut i64]) -> i64 { return all[0].*; }
fun array() {
    var n = 0;
    var all = [n.&mut];
    const task = cor look(all.&);
    for x <- all { //~ S0043
        x.* = 1;   //~ S0043
    }
    println(wait task);
}
fun list() {
    var n = 0;
    var all = collections.Vec![*mut i64]();
    all.push(n.&mut);
    const task = cor look_in(all.&);
    for x <- all { //~ S0043
        x.* = 1;   //~ S0043
    }
    println(wait task);
}
