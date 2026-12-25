//@ rule: fun.c_repeated
extern "C" fun printf(format: RawPtr, ...) -> i32;
extern "C" fun printf(format: RawPtr) -> i32; //~ S0001
fun main() {}
