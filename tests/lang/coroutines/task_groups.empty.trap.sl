//@ rule: coroutine.group
//@ trap: RT0015
import std.collections;
fun main() { println(Task.race(collections.Vec![Task![i64]]())); }
