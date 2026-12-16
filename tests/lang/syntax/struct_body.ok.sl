//@ rule: syntax.struct
struct S {
    a: i64;
    pub b: i64;
    fun get(self: *Self) -> i64 { return self.a; }
}
