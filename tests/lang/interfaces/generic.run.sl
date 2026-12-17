//@ rule: interface.value
import std.collections;
interface Sink![T] { fun put(self: *mut Self, x: T); fun count(self: *Self) -> usize; }
struct List { all: collections.Vec![String]; fun put(self: *mut Self, x: String) { self.all.push(move x); } fun count(self: *Self) -> usize { return self.all.len(); } }
struct Sum { n: i64; fun put(self: *mut Self, x: i64) { self.n += x; } fun count(self: *Self) -> usize { return self.n as usize; } }
fun fill![T](to: *mut Sink![T], x: T) { to.put(move x); }
fun main() {
    var l = List.{ all: collections.Vec![String]() };
    var s = Sum.{ n: 1 };
    fill(l.&mut as *mut Sink![String], String("one"));
    fill(s.&mut as *mut Sink![i64], 4);
    println(f"{l.count()} {s.count()}");
}
