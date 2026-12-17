//@ rule: trap.assert
//@ trap: RT0015
struct Point { x: i64; name: String; }
fun main() { const p = Point.{ x: 1, name: String("a") }; assert(p == Point.{ x: 2, name: String("a") }); }
