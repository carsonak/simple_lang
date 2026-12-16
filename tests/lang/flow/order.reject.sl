//@ rule: expr.order
// The value is made first, so it cannot take the place away.
struct Pair { name: String; n: i64; }

fun length(p: Pair) -> i64 { return p.name.len() as i64; }

fun main() {
    var p = Pair.{ name: String("a"), n: 1 };
    p.n = length(move p); //~ S0012
}
