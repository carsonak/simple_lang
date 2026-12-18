//@ rule: iface.fits_test
interface Shape { fun area(self: *Self) -> i64; }

fun outside![T](x: *T) -> i64 {
    if T fits Shape {
        return x.area();
    }
    return x.area(); //~ S0030
}

fun main() {}
