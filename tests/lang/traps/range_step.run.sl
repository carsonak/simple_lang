//@ rule: flow.range_step
fun step(n: i64) -> i64 { return n - 3; }
fun main() {
    for i <- (0..10).by(step(8)) { print(f"{i} "); }
    println("");
}
