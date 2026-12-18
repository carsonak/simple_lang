//@ rule: ref.cell
import std.collections;
import std.core;
import std.io;

fun main() {
    var cell = core.RefCell(collections.Vec![String]());
    var guard = cell.borrow_mut();
    guard.push(String("a"));
    const first = guard[..][0][..];
    guard.clear();
    println(first); //~ S0042
}
