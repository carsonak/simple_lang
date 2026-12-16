//@ rule: const.cycle
type T = U;
type U = T; //~ S0002
fun f(a: T) {}
