//@ rule: ref.coroutine

// The twin of coroutine.list.run.sl: the list keeps what its tasks borrow.
import std.collections;

fun plus(base: *i64, x: i64) -> i64 { return base.* + x; }

fun changed() -> i64 {
    var base = 10;
    var tasks = collections.Vec![Task![i64]]();
    for x <- 0..3 { tasks.push(cor plus(base.&, x)); }
    base += 1; //~ S0043
    return tasks.len() as i64;
}

// Its caller sees from the types that `base` may be kept in the list.
fun keep(tasks: *mut collections.Vec![Task![i64]], base: *i64) {
    for x <- 0..3 { tasks.push(cor plus(base, x)); }
}

fun main() {
    println(changed());
    var tasks = collections.Vec![Task![i64]]();
    {
        const base = 1;
        keep(tasks.&mut, base.&);
    }
    println(tasks.len()); //~ S0041
}
