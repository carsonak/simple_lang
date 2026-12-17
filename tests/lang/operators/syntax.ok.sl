//@ rule: op.symbol
struct A {
    x: i64;

    op ==(self: *Self, other: *Self) -> bool { return true; }
}

op A.+(self: *Self, other: *Self) -> Self { return self.*; }

fun main() {}
