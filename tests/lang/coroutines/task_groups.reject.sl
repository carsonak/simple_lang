//@ rule: coroutine.group
import std.collections;
fun one() -> i64 { return 1; }
fun read(at: *i64) -> i64 { return at.*; }
fun main() {
    const tasks = collections.Vec![Task![i64]].from([cor one()]);
    _ = Task.all(move tasks);
    println(tasks.len()); //~ S0012
    _ = Task.all(5); //~ S0022
    _ = Task.any(collections.Vec![Task![i64]]()); //~ S0030
    var x = 1;
    var readers = collections.Vec![Task![i64]]();
    readers.push(cor read(x.&));
    x = 2; //~ S0043
    _ = Task.all(move readers);
    x = 3;
}
