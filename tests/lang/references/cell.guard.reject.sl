//@ rule: ref.cell
import std.collections;
import std.core;
import std.io;

fun main() {
    var cell = core.RefCell(collections.Vec![String]());
    var guard = cell.borrow_mut();
    guard.get_mut().push(String("a"));
    const first = guard.get().as_slice()[0].as_str();
    guard.get_mut().clear();
    println(first); //~ S0042
}
