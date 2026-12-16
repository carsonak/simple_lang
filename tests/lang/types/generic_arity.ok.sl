//@ rule: generic.arity
struct Pair![A, B] { a: A; b: B; }
enum Maybe![T] { None, Some(T) }
fun first![T](a: T, b: T) -> T { return a; }
fun f(p: Pair![i64, bool], m: Maybe![i64]) -> i64 { return first![i64](1, 2); }
