//@ rule: name.once
struct S {
    a: i64;
    fun f(self: *Self) -> i64 { return 1; }
    fun f(self: *Self) -> i64 { return 2; } //~ S0001
}
