//@ rule: format.value
//@ matrix: level=0,2
import std.collections;
import std.core;
import std.sync;
import std.time;

enum Shape { Dot, Circle(f64), }
struct Pair![A, B] { a: A; b: B; }
struct Tagged {
    n: i64;
    fun fmt(self: *Self, buf: *mut FmtBuf) { buf.write_str(f"#{self.n}" as str); }
}

fun main() {
    println(collections.Vec.from([1, 2]));
    println(collections.Vec![i64](cap: 9));
    println(collections.Vec.from([collections.Vec.from(["a"]), collections.Vec![str]()]));
    println(collections.List.from([1, "a", 'b', 2.0]));
    println(collections.ByteBuf.from(b"hi"));
    var ring = collections.Deque.from([2, 3]);
    ring.push_front(1);
    println(ring);
    println(collections.BinaryHeap.from([1, 5]));
    println(collections.HashMap.from([(String("a"), Shape.Circle(1.5))]));
    println(collections.HashSet.from(['x']));
    println(f"{collections.HashMap![str, i64]()} {collections.HashSet![i64]()}");
    println(f"{collections.HashMap.from([(1, 1), (2, 2), (3, 3)])}".len());
    // Text has quotes inside another value, and names are short.
    println(Pair![str, String].{ a: "x", b: String("y") });
    println(f"{Option![i64].Some(3)} {Option![i64].None} {Shape.Dot}");
    // A type's own form counts there too.
    println(f"{Tagged.{ n: 1 }} {[Tagged.{ n: 2 }]} {(Tagged.{ n: 3 }, time.millis(5))}");
    println(f"{Tagged.{ n: 1 }:r}");
    println(f"{core.Cell(5)} {core.RefCell("a")} {sync.Atomic(initial: 5)}");
    println(f"{sync.Mutex(5)} {sync.RwLock(5)} {sync.Semaphore(1)} {sync.WaitGroup()}");
    const cell = core.RefCell(1);
    const lent = cell.borrow_mut();
    println(f"{cell} {lent}");
    println(f"[{collections.Vec.from([1, 2]):>8}]");
}
