//@ rule: ref.change
// What is made in a region may refer to what is there already, also through a borrowed region and
// through one that a struct holds.
import std.core;
struct Node { value: i64; next: core.Cell![Option![*Node]]; }

fun pair(r: *mut Region, value: i64) -> *Node {
    const a = r.alloc(Node.{ value: value, next: core.Cell(Option![*Node].None) });
    const b = r.alloc(Node.{ value: value + 1, next: core.Cell(Option![*Node].Some(a)) });
    a.next.set(Option![*Node].Some(b));
    return a;
}

struct Builder {
    memory: *mut Region;
    fun chain(self: *mut Self) -> i64 {
        const a = self.memory.alloc(Node.{ value: 1, next: core.Cell(Option![*Node].None) });
        const b = self.memory.alloc(Node.{ value: 2, next: core.Cell(Option![*Node].Some(a)) });
        return total(b);
    }
}

fun total(first: *Node) -> i64 {
    var sum = first.value;
    if const Some(second) = first.next.get() { sum += second.value; }
    return sum;
}

fun main() {
    region r {
        println(total(pair(r, 10)));
        var builder = Builder.{ memory: r };
        println(builder.chain());
    }
}
