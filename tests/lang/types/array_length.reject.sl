//@ rule: type.array_length
const N = -1;
fun size() -> i64 { return 4; }
fun f(a: [N]u8) {}      //~ S0007
fun g(a: [size()]u8) {} //~ S0007
