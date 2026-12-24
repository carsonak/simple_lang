//@ rule: fun.c_variadic
enum Shape { Dot, Box(i64) }
struct Loose { x: i64; }

extern "C" fun printf(format: RawPtr, ...) -> i32;

@[unsafe]
fun show(format: RawPtr, numbers: []i64) {
    _ = printf();                          //~ S0016
    _ = printf(format, "text");            //~ S0067
    _ = printf(format, String("text"));    //~ S0067
    _ = printf(format, numbers);           //~ S0067
    _ = printf(format, [1, 2]);            //~ S0067
    _ = printf(format, Shape.Dot);         //~ S0067
    _ = printf(format, Loose.{ x: 1 });    //~ S0065
    _ = printf(format, number: 1);         //~ S0056
    const f = printf;                      //~ S0010
}

fun main() {}
