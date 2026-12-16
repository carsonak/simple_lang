//@ rule: region.graph
import std.core;
struct Node { id: i64; next: core.Cell![core.Option![*Node]]; }
fun main() {
    region r {
        const a = r.alloc(Node.{ id: 1, next: core.Cell(core.Option![*Node].None) });
        const b = r.alloc(Node.{ id: 2, next: core.Cell(core.Option![*Node].Some(a)) });
        a.next.set(core.Option.Some(b));
        var at = a;
        for i <- 0..3 {
            print(f"{at.id} ");
            match at.next.get() { core.Option.Some(n) => { at = n; } core.Option.None => {} }
        }
    }
    println("");
}
