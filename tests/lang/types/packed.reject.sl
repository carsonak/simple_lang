//@ rule: struct.packed
packed struct Inner { n: u3; fun get(self: *Self) -> u3 { return self.n; } fun twice(self: Self) -> u3 { return self.n * 2; } }
packed struct Bits { low: u3; inner: Inner; }
packed struct Wrong { c: char; } //~ S0053
packed struct Pair![T] { a: T; b: bool; } //~ S0053
struct Plain { x: u3; }
packed struct Holds { plain: Plain; } //~ S0053
packed struct Ends { n: u3; fun drop(self: *mut Self) { } }
packed struct HoldsEnd { end: Ends; } //~ S0053
fun main() {
    var b = Bits.{ low: 1, inner: Inner.{ n: 2 } };
    const p = b.low.&; //~ S0054
    const m = b.inner.&mut; //~ S0054
    const n = b.inner.get(); //~ S0054
    const t = b.inner.twice();
    const w = b as u16; //~ S0034
    const v = 3 as u5 as Bits; //~ S0034
    const q = Pair![str].{ a: "a", b: true };
    const c = Bits.{ low: 1, inner: Inner.{ n: 2 } };
    c.low = 2; //~ S0005
}
