//@ rule: interface.coroutines
import std.core;
@[coroutines(any)]
interface Job { fun run(self: *Self) -> i64; }
interface Local { fun run(self: *Self) -> i64; }
@[cell] interface Odd { fun run(self: *Self) -> i64; } //~ S0052
struct Add { a: i64; fun run(self: *Self) -> i64 { return self.a; } }
struct Count { n: core.Rc![i64]; fun run(self: *Self) -> i64 { return self.n.*; } }
fun work(job: core.Owned![Local]) -> i64 { return job.run(); }
fun main() {
    const job = core.Owned(Add.{ a: 2 }) as core.Owned![Local];
    const t = cor work(move job); //~ S0043
    const c = core.Owned(Count.{ n: core.Rc(7) }) as core.Owned![Job]; //~ S0043
    println(wait t);
}
