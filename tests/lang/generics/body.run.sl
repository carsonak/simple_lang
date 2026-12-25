//@ rule: generic.bounds
// The accepted twins: `Copy` allows copies, everything else moves or lends.
import std.collections;
import std.core;
fun twice![T: Copy](a: T) -> (T, T) { return (a, a); }
fun taken![T: Copy](p: *T) -> T { return p.*; }
fun word_twice![T: Word](a: T) -> (T, T) { return (a, a); }
fun paired![T: core.Dup](a: T) -> (T, T) {
    const b = a.dup();
    return (move a, move b);
}
fun first![T](items: []T) -> *T { return items[0].&; }
fun peek![V](o: *Option![V]) -> *Option![V] { return o; }
fun one![T](item: T) -> collections.Vec![T] {
    var all = collections.Vec![T]();
    all.push(move item);
    return all;
}
fun lengths![N: usize](a: [N]i64) -> (usize, usize) { return (N, a.len()); }
fun main() {
    println(f"{twice(1)} {taken((2).&)} {word_twice(3 as u8)}");
    println(f"{paired(String("a"))}");
    const texts = [String("b"), String("c")];
    println(first(texts[..]).len());
    const text: Option![String] = Option.Some(String("d"));
    println(peek(text.&).is_some());
    println(f"{one(String("e"))[..]} {lengths([1, 2])}");
}
