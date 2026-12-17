//@ rule: op.method
struct Vec2 {
    x: i64;

    op +(self: *Self, other: *Self) -> Self { return Vec2.{ x: self.x + other.x }; }
    op +=(self: *mut Self, other: *Self) {}
    op -=(self: *mut Self, other: i64) {}              //~ S0060
    op -(self: Self, other: *Self) -> Self { return self; } //~ S0060
    op *(self: *Self, other: *Self) -> i64 { return 1; } //~ S0060
    op ==(self: *Self, other: *Self) -> i64 { return 1; } //~ S0060
    op <=>(self: *Self, other: *Self) -> bool { return true; } //~ S0060
    op ~(self: *Self, other: *Self) -> Self { return self.*; } //~ S0060
    op /![T](self: *Self, other: *Self) -> Self { return self.*; } //~ S0060
}

struct Other {
    x: i64;
}

struct Wrap![T] {
    v: T;
}

op Wrap![T: Numeric].+(self: *Self, other: *Self) -> Self {
    return Wrap![T].{ v: self.v + other.v };
}
op Wrap![T: Numeric].+(self: *Self, other: *Self) -> Self { //~ S0001
    return Wrap![T].{ v: self.v };
}

fun main() {
    const a = Vec2.{ x: 1 };
    const o = Other.{ x: 1 };
    _ = a + o; //~ S0028
    _ = a % a; //~ S0028
    _ = o + o; //~ S0028
    _ = a + 1; //~ S0028
    _ = -o; //~ S0013
    a += Vec2.{ x: 1 }; //~ S0005
    var c = a;
    c += c; //~ S0042 S0042
    var b = o;
    b += o; //~ S0028
    _ = Wrap![bool].{ v: true } + Wrap![bool].{ v: true }; //~ S0028
}
