//@ rule: syntax.enum
enum Color {
    Red,
    Green(i64),
    @[inline]
    fun f(self: *Self) -> i64 { return 1; }
}
