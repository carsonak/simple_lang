//@ rule: fun.directive
@[inlined] //~ S0052
fun twice(n: i64) -> i64 { return n * 2; }
@[noinline]
fun main() { println(twice(2)); }
