//@ rule: const.value
const A = 2 ** 100000000000; //~ S0003
fun f() -> bigint { return A; }
