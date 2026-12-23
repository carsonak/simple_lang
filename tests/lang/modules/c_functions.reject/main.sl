//@ rule: fun.c_repeated
import a;
extern "C" fun labs(n: i32) -> i64; //~ S0001
extern "C" fun abs(n: i32) -> i32;
extern "C" fun abs(n: i32) -> i32;
extern "C" fun abs(n: i32); //~ S0001
@[unsafe]
fun main() { println(labs(-2) + a.size(-3) + (abs(-1) as i64)); }
