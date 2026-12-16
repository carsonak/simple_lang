//@ rule: flow.for_range
import std.collections;
fun main() { var v: collections.Vec![str]; for x <- v { println(x); } } //~ S0013
