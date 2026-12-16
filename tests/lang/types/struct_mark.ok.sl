//@ rule: share.mark
@[coroutines(any)]
struct A { at: RawPtr; }
@[coroutines(one)]
struct B { n: i64; }
struct C { at: RawPtr; }
@[cell]
struct D { n: i64; @[unsafe] fun set(self: *Self) { ptr_write![i64](self.n.& as RawPtr, 1); } }
fun main() { }
