//@ rule: generic.arity
struct Pair![A, B] { a: A; b: B; }
enum Maybe![T] { None, Some(T) }
fun first![T](a: T, b: T) -> T { return a; }
fun f(p: Pair![i64]) {}                          //~ S0009
fun g(m: Maybe![i64, bool]) {}                   //~ S0009
fun h() -> i64 { return first![i64, bool](1, 2); } //~ S0009
