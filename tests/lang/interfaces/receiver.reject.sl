//@ rule: iface.fits_block
//@ rule: generic.interface
interface Shape { fun area(self: *Self) -> i64; }
interface Maker { fun make() -> i64; }
interface Taker { fun take(self: Self) -> i64; }
struct Changes { side: i64; fun area(self: *mut Self) -> i64 { self.side += 1; return self.side; } }
struct Takes { name: String; fun area(self: Self) -> i64 { return 1; } fun make(self: *Self) -> i64 { return 1; } }
struct NoSelf { side: i64; fun area() -> i64 { return 3; } fun take(self: *Self) -> i64 { return 1; } }
struct Unsafe { side: i64; @[unsafe(call)] fun area(self: *Self) -> i64 { return 1; } }
struct Wide { side: i64; @[target_feature("avx2")] fun area(self: *Self) -> i64 { return 1; } }
fun show(s: *Shape) {}
fun of![T: Shape](x: *T) {}
fun made![T: Maker](x: *T) {}
fun taken![T: Taker](x: *T) {}
fun main() {
    const a = Changes.{ side: 4 };
    show(a.& as *Shape); //~ S0008
    of(a.&); //~ S0008
    const b = Takes.{ name: String("b") };
    show(b.& as *Shape); //~ S0008
    made(b.&); //~ S0008
    const c = NoSelf.{ side: 1 };
    show(c.& as *Shape); //~ S0008
    taken(c.&); //~ S0008
    const d = Unsafe.{ side: 1 };
    show(d.& as *Shape); //~ S0008
    const e = Wide.{ side: 1 };
    show(e.& as *Shape); //~ S0008
}
