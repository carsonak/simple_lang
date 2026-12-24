//@ rule: fun.directive
@[inline] fun a() {}
@[noinline] fun b() {}
@[no_profile] fun c() {}
fun main() { a(); b(); c(); }
