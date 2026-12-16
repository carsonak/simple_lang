//@ rule: module.cycle
import a;
import b;
fun main() -> i64 { return a.f() + b.f(); }
