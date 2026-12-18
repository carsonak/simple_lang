//@ rule: iface.fits_block
interface Shape {
    fun area(self: *Self) -> i64;
    fun name(self: *Self) -> str;
}
struct Square { side: i64; }
struct Circle { r: i64; }
struct Line { len: i64; }

fits Shape for Square { //~ S0008
    fun area(self: *Self) -> i64 { return self.side * self.side; }
}

fits Shape for Circle { //~ S0008
    fun area(self: *Self) -> i64 { return 3 * self.r * self.r; }
    fun name(self: *Self) -> str { return "circle"; }
    fun radius(self: *Self) -> i64 { return self.r; }
}

fits Shape for Line { //~ S0008
    fun area(self: *Self) -> bool { return false; }
    fun name(self: *Self) -> str { return "line"; }
}

fits Ord for Line {} //~ S0008

fun main() {}
