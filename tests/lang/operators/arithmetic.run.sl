//@ rule: op.method

struct Vec2 {
    x: i64;
    y: i64;

    op +(self: *Self, other: *Self) -> Self {
        return Vec2.{ x: self.x + other.x, y: self.y + other.y };
    }
    op -(self: *Self, other: *Self) -> Self {
        return Vec2.{ x: self.x - other.x, y: self.y - other.y };
    }
    op -(self: *Self) -> Self {
        return Vec2.{ x: -self.x, y: -self.y };
    }
}

struct Text {
    s: String;

    op +(self: *Self, other: *Self) -> Self {
        return Text.{ s: f"{self.s}{other.s}" };
    }
    op *=(self: *mut Self, other: *Self) {
        self.s = f"{self.s}*{other.s}";
    }
}

enum Flag {
    Off,
    On,

    op ~(self: *Self) -> Self {
        return match self.* {
            Flag.Off => Flag.On,
            Flag.On => Flag.Off,
        };
    }
    op &(self: *Self, other: *Self) -> Self {
        if self.* == Flag.On and other.* == Flag.On {
            return Flag.On;
        }
        return Flag.Off;
    }
}

struct Wrap![T] {
    v: T;
}

op Wrap![T: Numeric].+(self: *Self, other: *Self) -> Self {
    return Wrap![T].{ v: self.v + other.v };
}

fun next(count: *mut usize) -> usize {
    count.* += 1;
    return count.* - 1;
}

fun main() {
    const a = Vec2.{ x: 1, y: 2 };
    const b = Vec2.{ x: 10, y: 20 };
    println(f"{a + b - a - a} {-a}");
    var sum = a;
    sum += b;
    sum -= sum;
    println(f"{sum}");

    // The target is computed once.
    var count: usize = 0;
    var all = [a, b];
    all[next(count.&mut)] += b;
    println(f"{all} {count}");

    var t = Text.{ s: String("a") };
    const u = Text.{ s: String("b") };
    t += u;
    t *= u;
    t = t + t + u;
    println(f"{t.s} {u.s}");
    println(f"{~Flag.Off} {Flag.On & ~Flag.On}");
    println(f"{(Wrap![i64].{ v: 1 } + Wrap![i64].{ v: 2 }).v}");
}
