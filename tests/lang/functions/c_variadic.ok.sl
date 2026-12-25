//@ rule: fun.c_variadic
import std.c;

@[layout(C)]
struct Point { x: i64; y: f64; }

extern "C" fun printf(format: RawPtr, ...) -> c.Int;
extern "C" fun with_comma(first: c.Int, ...,);

// The parameter that a call names still has to be there, and in its place.
@[unsafe]
pub fun show(format: RawPtr, letter: char, wide: i128) {
    _ = printf(format);
    _ = printf(format, 1, 2.0, true, letter, format, format as *u8, wide);
    _ = printf(format, Point.{ x: 1, y: 2.0 });
    with_comma(1);
}

// A function with a fixed number of arguments can be a value.
@[unsafe]
fun print_number(format: RawPtr, number: i64) { _ = printf(format, number); }

pub fun value() { const f = print_number; _ = f; }
