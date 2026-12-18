//@ rule: fun.directive
@[inline]
fun twice(n: i64) -> i64 { return n * 2; }
@[noinline]
fun main() { println(twice(2)); }
