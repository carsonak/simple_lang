//@ rule: module.own
// The program may use any name that a module uses.
import a;
struct Pair { x: i64; }
struct T { y: i64; }
const limit = 1;
fun helper() -> i64 { return 1; }
fun main() {
    const p = Pair.{ x: helper() + limit };
    println(f"{p.x} {a.total()} {a.same(T.{ y: 3 }).y}");
}
