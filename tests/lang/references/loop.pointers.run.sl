//@ rule: ref.change
//@ rule: ref.coroutine
import std.collections;
fun look(all: *[1]*mut i64) -> i64 { return all.*[0].*; }
fun look_in(all: *collections.Vec![*mut i64]) -> i64 { return all[0].*; }
fun array() {
    var n = 0;
    var all = [n.&mut];
    for x <- all { x.* += 1; }
    const task = cor look(all.&);
    println(wait task);
}
fun list() {
    var n = 0;
    var all = collections.Vec![*mut i64]();
    all.push(n.&mut);
    for x <- all { x.* += 2; }
    const task = cor look_in(all.&);
    println(wait task);
}
fun main() { array(); list(); }
