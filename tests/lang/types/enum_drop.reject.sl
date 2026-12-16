//@ rule: enum.drop
enum Shape {
    Dot,
    Box(i64),
    fun drop(self: *mut Self) {} //~ S0029
}
