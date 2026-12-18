//@ rule: flow.range_step
//@ rule: flow.for_range
fun main() {
    for i <- (0..10).by(3) { print(f"{i} "); }
    println("");
    for i <- (10..0).by(-1) { print(f"{i} "); }
    println("");
    // A step away from the end, and a start past it, run nothing.
    for i <- (0..10).by(-1) { print(f"{i} "); }
    for i <- 10..0 { print(f"{i} "); }
    var n = 0;
    for _ <- 0..3 { n += 1; }
    // Near the largest value, the last step does not wrap around.
    for _ <- (9223372036854775800..9223372036854775807).by(5) { n += 1; }
    for _ <- (0 as u8..255).by(100) { n += 10; }
    println(n);
}
