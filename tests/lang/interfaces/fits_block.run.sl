//@ rule: iface.fits_block
// A `fits` block gives a type the methods of an interface. They are methods of
// the type like any other, and bounds on the type's parameters make the fit
// hold only for the instances that meet them.
import std.core;

interface Shape {
    fun area(self: *Self) -> i64;
    fun name(self: *Self) -> str;
}

struct Square { side: i64; }

fits Shape for Square {
    fun area(self: *Self) -> i64 { return self.side * self.side; }
    fun name(self: *Self) -> str { return "square"; }
}

struct Celsius { deg: i64; }

fits core.Display for Celsius {
    fun fmt(self: *Self, out: *mut FmtBuf) {
        const text = f"{self.deg} C";
        out.write_str(text[..]);
    }
}

struct Pair![A, B] { first: A; second: B; }

fits core.Display for Pair![A: core.Display, B: core.Display] {
    fun fmt(self: *Self, out: *mut FmtBuf) {
        out.write_str("(");
        self.first.fmt(out);
        out.write_str(", ");
        self.second.fmt(out);
        out.write_str(")");
    }
}

fun total![T: Shape](shapes: []T) -> i64 {
    var sum = 0;
    for s <- shapes { sum += s.area(); }
    return sum;
}

fun main() {
    const s = Square.{ side: 3 };
    println(f"{s.name()} {s.area()} {total([s, Square.{ side: 2 }])}");
    const warm = Pair![Celsius, Celsius].{ first: Celsius.{ deg: 20 }, second: Celsius.{ deg: 25 } };
    println(f"{warm}");
    // Still a valid type, though it does not fit: its parts are no Display.
    const plain = Pair![i64, str].{ first: 1, second: "one" };
    println(f"{plain.first} {plain.second}");
}
