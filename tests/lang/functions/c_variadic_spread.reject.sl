//@ rule: fun.c_variadic
import std.collections;

struct Loose { x: i64; }
extern "C" fun printf(format: RawPtr, ...) -> i32;

@[unsafe]
fun check_spread(format: RawPtr, slice: []i32, vec: *collections.Vec![i32]) {
    const bad_tup = (1 as i32, "text");
    const bad_struct = (1 as i32, Loose.{ x: 2 });
    const pair = (1 as i32, 2 as i32);

    _ = printf(format, ...slice);      //~ S0067
    _ = printf(format, ...vec.*);      //~ S0067
    _ = printf(format, ...42);         //~ S0067
    _ = printf(format, ...bad_tup);    //~ S0067
    _ = printf(format, ...bad_struct); //~ S0065
    _ = printf(...pair);               //~ S0016
}

fun main() {}
