struct Pair { left: i64; right: i64; }
const LIMIT = 10;
fun helper() -> i64 { return 20; }
pub fun total() -> i64 {
    const p = Pair.{ left: LIMIT, right: helper() };
    return p.left + p.right;
}
pub fun same![T](x: T) -> T { return move x; }
