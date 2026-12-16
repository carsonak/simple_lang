//@ rule: module.cycle
import a;
fun main() -> i64 { return a.f(); }
