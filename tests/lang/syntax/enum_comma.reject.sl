//@ rule: syntax.enum
enum Color {
    Red;       //~ P0001
    Green,

    fun f(self: *Self) -> i64 { return ); } //~ P0009
}
