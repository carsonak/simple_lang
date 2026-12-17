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
        guard.push("a");
        guard.push("b");
        println(guard.as_slice()[0]);
        const all = guard.*.&mut;
        all.push("c");
        all.push("d");
        guard.push("e");
    }
    var mutex = sync.Mutex(collections.Vec![str]());
    var guard = mutex.lock();
    guard.push("a");
    guard.push("b");
    println(guard.as_slice()[0]);
}
