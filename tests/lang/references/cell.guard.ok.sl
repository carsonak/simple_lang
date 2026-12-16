//@ rule: ref.cell
// A guard in a variable is the way to the value as long as it lives.
import std.collections;
import std.core;
import std.io;
import std.sync;

fun main() {
    var cell = core.RefCell(collections.Vec![str]());
    {
        var guard = cell.borrow_mut();
        guard.get_mut().push("a");
        guard.get_mut().push("b");
        println(guard.get().as_slice()[0]);
        const all = guard.get_mut();
        all.push("c");
        all.push("d");
        guard.get_mut().push("e");
    }
    var mutex = sync.Mutex(collections.Vec![str]());
    var guard = mutex.lock();
    guard.get_mut().push("a");
    guard.get_mut().push("b");
    println(guard.get().as_slice()[0]);
}
