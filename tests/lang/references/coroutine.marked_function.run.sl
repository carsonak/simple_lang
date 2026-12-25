//@ rule: type.function_coroutines
// A function that several coroutines may call can be started by whoever gets it.
import std.collections;
import std.sync;
type Handler = @[coroutines(any)] fun(i64) -> i64;
struct Server { handle: Handler; name: String; }
fun both(f: @[coroutines(any)] fun(i64) -> i64) -> i64 {
    const a = cor f(1);
    const b = cor f(2);
    return wait a + wait b;
}
fun Server.run(self: *Self, n: i64) -> i64 {
    var tasks = collections.Vec![Task![i64]]();
    for i <- 0..n { tasks.push(cor (self.handle)(i)); }
    var sum = 0;
    for t <- move tasks { sum += wait t; }
    return sum;
}
fun twice(x: i64) -> i64 { return x * 2; }
fun once(f: fun(i64) -> i64) -> i64 { return f(5); }
fun pass_on(f: Handler) -> i64 { return both(f) + once(f); }
fun main() {
    println(both(twice));
    const base = 10;
    println(both(fun[base](x: i64) -> i64 { return x + base; }));
    const seen = sync.Arc(sync.Mutex(0));
    const mine = seen.dup();
    const count = fun[move mine](x: i64) -> i64 { var n = mine.lock(); n.* += x; return n.*; };
    _ = both(count);
    println(seen.lock().*);
    const list = [1, 2, 3];
    const all = list[..];
    println(both(fun[all](i: i64) -> i64 { return all[i]; }));
    println(pass_on(twice));
    const its = seen.dup();
    const s = Server.{ handle: fun[move its](x: i64) -> i64 { its.lock().* += 1; return x; }, name: String("s") };
    println(s.run(100));
    println(f"{seen.lock().*} {s.name}");
}
