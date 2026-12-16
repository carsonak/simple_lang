//@ rule: share.coroutines
//@ rule: share.mark
@[coroutines(any)] //~ S0052
struct A { n: i64; }
@[coroutines(one)] //~ S0052
struct B { at: RawPtr; }
@[coroutines(two)] //~ S0052
struct C { at: RawPtr; }
@[cell] //~ S0052
struct D { n: i64; fun set(self: *mut Self) { self.n = 1; } }
@[shared] //~ S0052
struct E { n: i64; }
fun main() { }
