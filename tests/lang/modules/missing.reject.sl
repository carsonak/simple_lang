//@ rule: module.import
import std.core;
import std.no_such_module; //~ M0001
fun main() {}
