//@ rule: iface.fits_block
//@ flags: -g
// A bounded `fmt` that an instance meets is made once, even when a printed
// value asks for it again.
import std.core;

struct Celsius { deg: i64; }

fits core.Display for Celsius {
    fun fmt(self: *Self, out: *mut FmtBuf) { out.write_str("C"); }
}

struct Pair![A, B] { first: A; second: B; }

fits core.Display for Pair![A: core.Display, B: core.Display] {
    fun fmt(self: *Self, out: *mut FmtBuf) {
        self.first.fmt(out);
        self.second.fmt(out);
    }
}

fun main() {
    const p = Pair![Celsius, Celsius].{ first: Celsius.{ deg: 1 }, second: Celsius.{ deg: 2 } };
    println(f"{p}");
}
// CHECK-NOT: Pair__Celsius__Celsius.fmt.1
// CHECK: define {{.*}}@Pair__Celsius__Celsius.fmt(
// CHECK-NOT: Pair__Celsius__Celsius.fmt.1
