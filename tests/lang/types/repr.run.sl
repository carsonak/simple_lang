//@ rule: fmt.repr
// What `repr` prints is code that makes the value again.
import std.collections;
import std.core;

enum Place![T] { Here(T), Away, }
struct Point { x: i64; at: Place![i64]; }

fun main() {
    assert(f"{collections.Vec![i64](cap: 3):r}" == "collections.Vec![i64](cap: 3)");
    assert(f"{collections.Vec![collections.Vec![(i64, str)]](cap: 2):r}" == "collections.Vec![collections.Vec![(i64, str)]](cap: 2)");
    assert(f"{collections.List(cap: 4):r}" == "collections.List(cap: 4)");
    assert(f"{collections.ByteBuf(cap: 64):r}" == "collections.ByteBuf(cap: 64)");
    assert(f"{collections.Deque![bool](cap: 8):r}" == "collections.Deque![bool](cap: 8)");
    assert(f"{collections.BinaryHeap![u8](cap: 5):r}" == "collections.BinaryHeap![u8](cap: 5)");
    assert(f"{collections.HashMap![str, core.Option![f64]](cap: 16):r}" == "collections.HashMap![str, core.Option![f64]](cap: 16)");
    assert(f"{collections.HashSet![i64](cap: 32):r}" == "collections.HashSet![i64](cap: 32)");
    assert(f"{Point.{ x: 1, at: Place![i64].Here(2) }:r}" == "Point.{ x: 1, at: Place![i64].Here(2) }");
    println("all the same");
}
