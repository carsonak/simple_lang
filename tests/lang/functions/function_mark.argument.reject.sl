//@ rule: fun.directive
@[inline("x")] fun a() {} //~ S0052
@[noinline("x")] fun b() {} //~ S0052
@[no_profile("x")] fun c() {} //~ S0052
fun main() { a(); b(); c(); }
