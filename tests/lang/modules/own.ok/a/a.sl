struct Pair { left: i64; right: i64; }
const limit = 10;
fun helper() -> i64 { return 20; }
pub fun total() -> i64 {
    const p = Pair.{ left: limit, right: helper() };
    return p.left + p.right;
}
pub fun same![T](x: T) -> T { return move x; }
