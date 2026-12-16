//@ rule: module.own
import a;
struct Pair { x: i64; }
const limit = 1;
fun helper() -> i64 { return 1; }
fun main() {
    const p = Pair.{ x: helper() + limit };
    println(f"{p.x} {a.total()}");
}
