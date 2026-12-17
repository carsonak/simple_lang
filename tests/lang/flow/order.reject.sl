//@ rule: expr.order
// The value is made first, so it cannot take the place away.
struct Pair { name: String; n: i64; }

fun taken(p: Pair) -> i64 { return p.name.len() as i64; }
fun length(p: *Pair) -> i64 { return p.name.len() as i64; }
fun both(n: i64, p: Pair) -> i64 { return n; }

fun main() {
    var p = Pair.{ name: String("a"), n: 1 };
    p.n = taken(move p); //~ S0012

    // Arguments and fields are made as they are written, not as they are declared.
    var q = Pair.{ name: String("a"), n: 1 };
    _ = both(n: length(q.&), p: move q);
    q = Pair.{ name: String("a"), n: 1 };
    _ = both(p: move q, n: length(q.&)); //~ S0012
    const s = String("a");
    _ = Pair.{ n: s.len() as i64, name: move s };
    const t = String("a");
    _ = Pair.{ name: move t, n: t.len() as i64 }; //~ S0012
}
