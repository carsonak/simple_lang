//@ rule: generic.bounds
// A mistake in a generic function is reported where it is written, though nobody calls it.
import std.collections;
fun twice![T](a: T) -> (T, T) { return (a, a); } //~ S0012
fun taken![T](p: *T) -> T { return p.*; } //~ S0024
fun first![T](items: []T) -> T { return items[0]; } //~ S0024
fun after![T](a: T) -> T {
    const b = move a;
    println("moved");
    return a; //~ S0012
}
fun peek![V](o: *Option![V]) -> Option![*V] {
    if const Some(value) = o.* { return Option.Some(value.&); } //~ S0041
    return Option.None;
}
struct Box![T] {
    value: T;
    fun copied(self: *Self) -> T { return self.value; } //~ S0024
    fun both![U](self: *Self, u: U) -> (U, U) { return (u, u); } //~ S0012
}
fun grown![T](item: T) -> collections.Vec![T] {
    var all = collections.Vec![T]();
    all.push(item); //~ S0023
    all.push(move item);
    return all;
}
fun main() {}
