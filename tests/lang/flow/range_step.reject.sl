//@ rule: flow.range_step
fun main() {
    for i <- (0..10).by(0) { print(f"{i} "); } //~ S0064
}
