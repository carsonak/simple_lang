//@ rule: iface.fits_test
interface Shape { fun area(self: *Self) -> i64; }
struct Square { side: i64; fun area(self: *Self) -> i64 { return self.side * self.side; } }
struct Plain { n: i64; }

fun area_or![T](x: *T, fallback: i64) -> i64 {
    if T fits Shape {
        return x.area();
    } else {
        return fallback;
    }
}

fun main() {
    const sq = Square.{ side: 3 };
    const pl = Plain.{ n: 1 };
    println(f"{area_or(sq.&, -1)} {area_or(pl.&, -1)} {area_or(5.&, -2)}");
    assert(Square fits Shape);
    assert(not (Plain fits Shape));
    const a = sq as Any;
    const b = pl as Any;
    println(f"{a fits Shape} {b fits Shape}");
}
