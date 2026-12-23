//@ rule: fun.c_repeated
// Both modules use the same C function.
import a;
extern "C" fun labs(n: i64) -> i64;
@[unsafe]
fun main() { println(labs(-2) + a.size(-3)); }
