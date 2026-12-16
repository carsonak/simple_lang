//@ rule: generic.bounds
import std.core;
struct P { x: i64; }
fun largest![T: Ord](a: T, b: T) -> T { if a < b { return b; } return a; }
fun add![T](a: T, b: T) -> T { return a + b; } //~ S0028
fun f(p: P) { _ = largest(p, p); }             //~ S0008
fun twice![T: Copy](x: T) -> (T, T) { return (x, x); }
struct Writer { to: *mut i64; }
fun copies(w: Writer, s: String, n: bigint) {
    _ = twice(move s);      //~ S0008
    _ = twice(move w);      //~ S0008
    _ = twice(n);           //~ S0008
    const c = core.Cell(String("text"));
    _ = c.get();            //~ S0008
}
