//@ rule: iface.fits_test
interface Shape { fun area(self: *Self) -> i64; }
interface Named { fun name(self: *Self) -> str; }

fun about![T](x: *T) -> str {
    if T fits Shape {
        return "shape";
    } else if T fits Named {
        _ = x.area(); //~ S0030
        return x.name();
    } else {
        return x.name(); //~ S0030
    }
}

fun main() {}
