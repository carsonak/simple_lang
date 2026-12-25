//@ rule: fmt.repr
// What `{x:r}` prints is code that makes the value again. `tests/driver/test_output.cpp` compiles
// such code; here is what it looks like.
import std.collections;
import std.core;
import std.sync;
import std.time;

enum Place![T] { Here(T), Away, }
struct Point { x: i64; at: Place![i64]; name: String; }

fun main() {
    println(f"{collections.Vec.from([1, 2]):r}");
    println(f"{collections.Vec![collections.Vec![(i64, str)]](cap: 2):r}");
    println(f"{collections.Vec.from([collections.Vec.from([1.0]), collections.Vec![f64]()]):r}");
    println(f"{collections.List.from([1, "a", 2.5]):r}");
    println(f"{collections.ByteBuf.from(b"hi"):r}");
    println(f"{collections.Deque.from([true, false]):r}");
    println(f"{collections.BinaryHeap.from([1, 5]):r}");
    println(f"{collections.HashMap.from([("a", core.Option![f64].Some(1.5))]):r}");
    println(f"{collections.HashSet.from(['x']):r}");
    println(f"{Point.{ x: 1, at: Place![i64].Here(2), name: String("n") }:r}");
    println(f"{(core.Rc(5), core.Owned("own"), sync.Arc(1.0)):r}");
    println(f"{(core.Cell(5), core.RefCell(String("a")), sync.Atomic(initial: 5)):r}");
    println(f"{String("tab\t"):r} {"text":r} {'c':r} {2.0:r} {time.millis(5):r}");
}
