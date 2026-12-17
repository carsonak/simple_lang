//@ rule: op.symbol
struct A {
    x: i64;

    op !=(self: *Self, other: *Self) -> bool { return true; } //~ P0018
    op <(self: *Self, other: *Self) -> bool { return true; } //~ P0018
    pub op ==(self: *Self, other: *Self) -> bool { return true; } //~ P0018
    op and(self: *Self, other: *Self) -> bool { return true; } //~ P0018
    op =(self: *Self, other: *Self) -> bool { return true; } //~ P0018
    op []=(self: *mut Self, i: i64, v: i64) { } //~ P0018
    op **(self: *Self, other: *Self) -> Self { return self.*; } //~ P0018
}

op +(self: *A, other: *A) -> A { return self.*; } //~ P0018

fun main() {}
