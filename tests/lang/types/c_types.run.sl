//@ rule: type.c_types
//@ matrix: level=0,2
import std.c;

extern "C" fun labs(number: c.Long) -> c.Long;
extern "C" fun abs(number: c.Int) -> c.Int;

@[unsafe]
fun main() {
    println(f"{labs(-7)} {abs(-3)}");
    println(f"{size_of![c.Char]()} {size_of![c.Short]()} {size_of![c.UShort]()}");
    println(f"{size_of![c.Int]() == size_of![c.UInt]()} {size_of![c.Long]() == size_of![c.ULong]()}");
    println(f"{size_of![c.LongLong]()} {size_of![c.ULongLong]()} {~(0 as c.UInt) > 0} {~(0 as c.Int) > 0}");
}
