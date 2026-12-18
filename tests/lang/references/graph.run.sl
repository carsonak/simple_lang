//@ rule: region.graph
import std.core;
struct Node { id: i64; next: core.Cell![Option![*Node]]; }
fun main() {
    region r {
        const a = r.alloc(Node.{ id: 1, next: core.Cell(Option![*Node].None) });
        const b = r.alloc(Node.{ id: 2, next: core.Cell(Option![*Node].Some(a)) });
        a.next.set(Option.Some(b));
        var at = a;
        for _i <- 0..3 {
            print(f"{at.id} ");
            match at.next.get() { Option.Some(n) => { at = n; } Option.None => {} }
        }
    }
    println("");
}
