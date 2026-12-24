//@ rule: flow.range_step
fun main() {
    var step: i32 = 2;
    for i <- (0..10).by(step) { println(i); } //~ S0010
    for i <- (0..10).by(1.5) { println(i); } //~ S0010
    for i <- (0..10).by("a") { println(i); } //~ S0010
}
