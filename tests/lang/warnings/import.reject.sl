//@ rule: warn.import
//@ flags: --deny-warnings
import std.collections; //~ W0002
import std.io as out; //~ W0002
fun main() { println("no module used"); }
