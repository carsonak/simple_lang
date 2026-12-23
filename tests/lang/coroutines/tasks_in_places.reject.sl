//@ rule: ref.coroutine
import std.collections;
fun read(at: *i64) -> i64 { return at.*; }
fun count(pool: *Pool) -> i64 { return pool.tasks.len() as i64; }
struct Pool {
    tasks: collections.Vec![Task![i64]];
    n: i64;
    /// Callers would take it for a task that was in the pool.
    fun start(self: *Self) -> Task![i64] {
        return cor count(self); //~ S0041
    }
    fun start_reading(self: *Self) -> Task![i64] {
        return cor read(self.n.&); //~ S0041
    }
}
fun main() {
    var x = 1;
    var readers = collections.Vec![Task![i64]]();
    readers.push(cor read(x.&));
    var others = collections.Vec![Task![i64]]();
    for reader <- move readers { others.push(move reader); }
    x = 2; //~ S0043
    _ = Task.all(move others);
}
