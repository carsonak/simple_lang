//@ rule: iface.fits_test
interface Shape { fun area(self: *Self) -> i64; }
interface Named { fun name(self: *Self) -> str; }
struct Square { side: i64; fun area(self: *Self) -> i64 { return self.side * self.side; } }
struct Dog { fun name(self: *Self) -> str { return "rex"; } }
struct Rock { w: i64; }

fun about![T](x: *T) -> str {
    if T fits Shape {
        return if x.area() > 10 { yield "big shape"; } else { yield "shape"; };
    } else if T fits Named {
        return x.name();
    } else {
        return "nothing";
    }
}

fun main() {
    const sq = Square.{ side: 4 };
    const d = Dog.{};
    const r = Rock.{ w: 1 };
    println(f"{about(sq.&)} {about(d.&)} {about(r.&)}");
}
