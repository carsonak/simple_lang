//@ rule: ref.coroutine
import std.collections;
fun one() -> i64 { return 1; }
fun read(at: *i64) -> i64 { return at.*; }
fun pass_on(task: Task![i64]) -> i64 { return wait task; }
struct Pool {
    tasks: collections.Vec![Task![i64]];
    /// The task that is returned was in the pool. It does not use the pool.
    fun take(self: *mut Self) -> Option![Task![i64]] { return self.tasks.pop(); }
}
fun main() {
    // From one collection to another, and into other tasks.
    var tasks = collections.Vec![Task![i64]]();
    for _ <- 0..3 { tasks.push(cor one()); }
    var others = collections.Vec![Task![i64]]();
    for task <- move tasks { others.push(cor pass_on(move task)); }
    var pool = Pool.{ tasks: move others };
    var taken = collections.Vec![Task![i64]]();
    for {
        match pool.take() {
            Option.Some(task) => { taken.push(move task); },
            Option.None => { break; },
        }
    }
    pool.tasks.push(cor one());
    _ = Task.all(move taken);

    // What a task uses goes with it.
    var x = 1;
    var readers = collections.Vec![Task![i64]]();
    readers.push(cor read(x.&));
    match readers.pop() {
        Option.Some(task) => { println(wait task); },
        Option.None => {},
    }
    _ = Task.all(move readers);
    x = 2;
    println(x);
}
