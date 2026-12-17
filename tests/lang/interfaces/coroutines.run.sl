//@ rule: interface.coroutines
import std.core;
@[coroutines(any)]
interface Job { fun run(self: *Self) -> i64; }
interface Local { fun run(self: *Self) -> i64; }
struct Add { a: i64; name: String; fun run(self: *Self) -> i64 { return self.a + self.name.len() as i64; } }
struct Count { n: core.Rc![i64]; fun run(self: *Self) -> i64 { return self.n.*; } }
fun work(job: core.Owned![Job]) -> i64 { return job.run(); }
fun start![T: Job](x: *T) -> i64 { const t = cor x.run(); return wait t; }
fun main() {
    const job = core.Owned(Add.{ a: 2, name: String("four") }) as core.Owned![Job];
    const t = cor work(move job);
    println(wait t);
    const add = Add.{ a: 1, name: String("name") };
    const lent = add.& as *Job;
    const u = cor lent.run();
    println(wait u);
    println(start(add.&));
    const c = core.Owned(Count.{ n: core.Rc(7) }) as core.Owned![Local];
    println(c.run());
}
