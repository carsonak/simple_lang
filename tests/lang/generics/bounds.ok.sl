//@ rule: generic.bounds
fun largest![T: Ord](a: T, b: T) -> T { if a < b { return b; } return a; }
fun f() -> i64 { return largest(1, 2); }
struct Pod { a: i64; b: (str, *i64); }
fun twice![T: Copy](x: T) -> (T, T) { return (x, x); }
fun copies(p: Pod) {
    _ = twice(p);
    _ = twice([1, 2]);
    _ = twice("text");
}
